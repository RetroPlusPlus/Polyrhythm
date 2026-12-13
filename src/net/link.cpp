// A link: the transports a game hands it, every peer on them in one table, and one thread that moves each
// peer's frames between its transport and the queues the game sends into and reads from.
//
// After a peer is added, only the link's thread touches its stream, its socket, the bytes it is cutting
// into frames and the bytes it is writing. The game's calls touch the rest of the peer — its status, the
// frames that arrived, the frames waiting to go — under the link's mutex, and encode and decode outside it.

#include "retropp/messages.h"

#include "src/net/frame.h"
#include "src/net/in_process.h"
#include "src/net/socket.h"

#include <array>
#include <atomic>
#include <cstring>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace retropp::net {
namespace detail {
namespace {

// The most bytes one receive takes from a transport.
constexpr std::size_t kReadChunk = 64 * 1024;

// The address the wake socket binds and pokes itself at.
constexpr const char* kWakeHost = "127.0.0.1";

std::chrono::nanoseconds steadyNow() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch());
}

// An unnamed host is every interface's IPv4 address, so one call binds the same family on every OS.
Endpoint named(const Endpoint& at) {
    return at.host.empty() ? Endpoint{.host = "0.0.0.0", .port = at.port} : at;
}

}  // namespace

// A datagram socket on the loopback that the link's thread waits on beside its transports. A send, a new
// transport, a hang-up, the destructor and bytes arriving on an in-process pair each poke it with one
// byte, and a poke is skipped while one is already waiting to be read.
struct Waker {
    OwnedSocket       socket;
    std::uint16_t     port = 0;
    std::atomic<bool> pending{false};

    void poke() noexcept {
        if (pending.exchange(true, std::memory_order_acq_rel)) return;
        const std::array<std::byte, 1> one{};
        if (sendDatagram(socket.get(), Endpoint{.host = kWakeHost, .port = port}, one).status != Status::Ok) {
            pending.store(false, std::memory_order_release);
        }
    }

    // Reads every poke waiting, then takes the pending mark down. A poke made after that sends again; one
    // made before it is the thread's to see in the pass that follows.
    void drain() noexcept {
        std::array<std::byte, 16> sink{};
        Endpoint                  from;
        for (;;) {
            const Transfer got = receiveDatagram(socket.get(), sink, from);
            if (got.status != Status::Ok && got.status != Status::Truncated) break;
        }
        (void)pending.exchange(false, std::memory_order_acq_rel);
    }
};

// One frame that arrived and has not been read: where its bytes lie in the peer's arrived bytes, and what
// the game is handed beside its fields.
struct InFrame {
    MessageId                message = 0;
    std::size_t              offset  = 0;
    std::size_t              length  = 0;  // the whole frame, header included
    std::uint64_t            sequence = 0;
    std::chrono::nanoseconds at{};
};

// A datagram socket the link reads from and sends through. A bound one makes a peer of whoever sends it a
// declared message; a dialing one carries the datagram peers the game opened, and drops a datagram from
// anyone else.
struct DatagramRecord {
    OwnedSocket socket;
    bool        takesPeers = false;
    std::string any;  // a dialing socket's bound host: "0.0.0.0" or "::", the family of the peers it carries

    // The link's thread's alone: whether a peer on this socket has bytes to send.
    bool owed = false;
};

struct PeerRecord {
    // Set before the peer is in the table and never changed: the socket a datagram peer speaks through, null
    // for a stream peer.
    DatagramRecord* datagram = nullptr;

    // The link's thread's alone once the peer is in the table.
    std::unique_ptr<Stream> stream;
    SocketHandle            socket{};               // invalid for one end of an in-process pair
    TlsStream*              handshaking = nullptr;  // the stream, while its server handshake runs
    std::vector<std::byte>  assembly;               // bytes read and still to be cut into frames
    std::vector<std::byte>  sending;                // bytes taken from `outgoing`, written from `sendingHead`
    std::size_t             sendingHead = 0;
    bool                    streamGone  = false;

    // Under the link's mutex. A datagram peer's address is set before the peer is in the table and never
    // changed, so the link's thread reads it without the mutex.
    Endpoint               address;
    Status                 status    = Status::Ok;
    bool                   connected = true;
    bool                   hangUp    = false;  // the game closed it; the thread closes the stream
    bool                   held      = false;  // over kStreamBudget: not read until the game drains it
    std::vector<std::byte> outgoing;           // frames the game sent and the thread has not taken
    std::size_t            sendingLeft = 0;    // what is left of `sending`, for the budget
    std::vector<InFrame>   frames;             // arrived, in order
    std::vector<std::byte> arrivedBytes;       // the frames' bytes
    std::size_t            arrivedTotal = 0;   // the bytes of the frames the game has to read
    std::uint64_t          nextSequence = 0;
};

struct ListenerRecord {
    OwnedSocket                    socket;
    std::optional<TlsServerConfig> presenting;
};

// Bytes aligned for any Arrived<T>, kept between reads of one message so a steady state allocates nothing.
struct ArrivedStorage {
    std::byte*  data      = nullptr;
    std::size_t capacity  = 0;
    std::size_t alignment = 0;

    ArrivedStorage() = default;
    ArrivedStorage(const ArrivedStorage&)            = delete;
    ArrivedStorage& operator=(const ArrivedStorage&) = delete;
    ~ArrivedStorage() { release(); }

    std::byte* reserve(std::size_t bytes, std::size_t align) {
        if (bytes <= capacity && align <= alignment) return data;
        release();
        alignment = align > alignof(std::max_align_t) ? align : alignof(std::max_align_t);
        data      = static_cast<std::byte*>(::operator new(bytes, std::align_val_t{alignment}));
        capacity  = bytes;
        return data;
    }

    void release() noexcept {
        if (data != nullptr) ::operator delete(data, std::align_val_t{alignment});
        data     = nullptr;
        capacity = 0;
    }
};

// A frame taken out of a peer's queue for decoding on the game's thread.
struct TakenFrame {
    int                      peer     = 0;
    std::size_t              offset   = 0;
    std::size_t              length   = 0;
    std::uint64_t            sequence = 0;
    std::chrono::nanoseconds at{};
};

struct LinkState {
    std::mutex                                   mutex;
    MessageMap                                   map;
    std::vector<std::unique_ptr<PeerRecord>>     peers;
    std::vector<std::unique_ptr<ListenerRecord>> listeners;
    std::vector<std::unique_ptr<DatagramRecord>> datagrams;
    std::shared_ptr<Waker>                       waker;
    std::thread                                  thread;
    std::atomic<bool>                            stop{false};

    // The game's thread's alone.
    std::vector<std::byte>                encoded;
    std::vector<std::byte>                takenBytes;
    std::vector<TakenFrame>               taken;
    std::array<ArrivedStorage, kMaxMessages> storage;

    // The link's thread's alone.
    std::vector<Waiting>         waits;
    std::vector<PeerRecord*>     waitPeers;  // the peer behind each wait past the wake and the listeners
    std::vector<PeerRecord*>     serving;
    std::vector<ListenerRecord*> listening;
    std::vector<DatagramRecord*> receiving;
    std::vector<std::byte>       readBuffer     = std::vector<std::byte>(kReadChunk);
    std::vector<std::byte>       datagramBuffer = std::vector<std::byte>(kFrameHeaderBytes + kMaxFrameBytes);

    void poke() const noexcept {
        if (waker != nullptr) waker->poke();
    }
};

namespace {

// How many more bytes complete the frame at the front of `assembly`: none when it holds no part of one.
std::size_t restOfFrame(const std::vector<std::byte>& assembly) {
    if (assembly.empty()) return 0;
    if (assembly.size() < kFrameHeaderBytes) return kFrameHeaderBytes - assembly.size();
    const FrameHeader header = readFrameHeader(assembly);
    return kFrameHeaderBytes + header.length - assembly.size();
}

void markClosed(LinkState& state, PeerRecord& peer, Status why) {
    {
        const std::lock_guard<std::mutex> guard(state.mutex);
        peer.status    = why;
        peer.connected = false;
    }
    peer.handshaking = nullptr;
    peer.stream.reset();
    peer.streamGone = true;
}

// Cut every whole frame off the front of the peer's assembly into its arrived frames. A frame whose message
// the map does not declare, or whose length is not its row's, is stepped over by its length.
void cutFrames(LinkState& state, PeerRecord& peer, std::chrono::nanoseconds at) {
    std::size_t at_ = 0;
    {
        const std::lock_guard<std::mutex> guard(state.mutex);
        while (peer.assembly.size() - at_ >= kFrameHeaderBytes) {
            const std::span<const std::byte> rest(peer.assembly.data() + at_, peer.assembly.size() - at_);
            const FrameHeader                header = readFrameHeader(rest);
            const std::size_t                whole  = kFrameHeaderBytes + header.length;
            if (rest.size() < whole) break;

            const MessageRow* row = state.map.row(header.message);
            if (row != nullptr && row->format.size() == header.length) {
                peer.frames.push_back(InFrame{.message  = header.message,
                                              .offset   = peer.arrivedBytes.size(),
                                              .length   = whole,
                                              .sequence = peer.nextSequence++,
                                              .at       = at});
                peer.arrivedBytes.insert(peer.arrivedBytes.end(), rest.begin(),
                                         rest.begin() + static_cast<std::ptrdiff_t>(whole));
                peer.arrivedTotal += whole;
            }
            at_ += whole;
        }
    }
    peer.assembly.erase(peer.assembly.begin(), peer.assembly.begin() + static_cast<std::ptrdiff_t>(at_));
}

// Read what the peer's transport holds, until it answers WouldBlock or the peer's arrived frames pass the
// budget with no frame part-read.
void readPeer(LinkState& state, PeerRecord& peer) {
    for (;;) {
        std::size_t most = kReadChunk;
        {
            const std::lock_guard<std::mutex> guard(state.mutex);
            if (peer.arrivedTotal > kStreamBudget) {
                const std::size_t rest = restOfFrame(peer.assembly);
                if (rest == 0) {
                    peer.held = true;
                    return;
                }
                most = rest < kReadChunk ? rest : kReadChunk;
            }
        }

        const Transfer got = peer.stream->receive(std::span<std::byte>(state.readBuffer.data(), most));
        if (got.status == Status::Ok && got.bytes > 0) {
            const auto read = state.readBuffer.begin();
            peer.assembly.insert(peer.assembly.end(), read, read + static_cast<std::ptrdiff_t>(got.bytes));
            cutFrames(state, peer, steadyNow());
            continue;
        }
        if (got.status == Status::Ok || got.status == Status::WouldBlock) return;
        markClosed(state, peer, Status::Closed);
        return;
    }
}

// Write what the peer owes, until its transport answers WouldBlock or nothing is left.
void writePeer(LinkState& state, PeerRecord& peer) {
    for (;;) {
        if (peer.sendingHead == peer.sending.size()) {
            const std::lock_guard<std::mutex> guard(state.mutex);
            peer.sending.clear();
            peer.sendingHead = 0;
            std::swap(peer.sending, peer.outgoing);
            peer.sendingLeft = peer.sending.size();
            if (peer.sending.empty()) return;
        }

        const std::span<const std::byte> left(peer.sending.data() + peer.sendingHead,
                                               peer.sending.size() - peer.sendingHead);
        const Transfer                   put = peer.stream->send(left);
        if (put.status == Status::Ok && put.bytes > 0) {
            peer.sendingHead += put.bytes;
            const std::lock_guard<std::mutex> guard(state.mutex);
            peer.sendingLeft = peer.sending.size() - peer.sendingHead;
            continue;
        }
        if (put.status == Status::Ok || put.status == Status::WouldBlock) return;
        markClosed(state, peer, Status::Closed);
        return;
    }
}

// Push the oldest frame out of a datagram peer's arrived frames, keeping the rest in order and their bytes
// packed.
void evictOldest(PeerRecord& peer) {
    const InFrame oldest = peer.frames.front();
    peer.frames.erase(peer.frames.begin());
    const auto from = peer.arrivedBytes.begin() + static_cast<std::ptrdiff_t>(oldest.offset);
    peer.arrivedBytes.erase(from, from + static_cast<std::ptrdiff_t>(oldest.length));
    for (InFrame& frame : peer.frames) {
        if (frame.offset > oldest.offset) frame.offset -= oldest.length;
    }
    peer.arrivedTotal -= oldest.length;
}

// One datagram that reached `socket` from `from`. It is the sender's when it is exactly one frame of a
// declared message at its row's length, and the sender is a peer on this socket — matched by the literal
// host and port — or the socket is a bound one, which makes the sender a peer. Anything else is dropped.
void takeDatagram(LinkState& state, DatagramRecord& socket, const Endpoint& from, std::span<const std::byte> bytes,
                  std::chrono::nanoseconds at) {
    if (bytes.size() < kFrameHeaderBytes) return;
    const FrameHeader header = readFrameHeader(bytes);
    if (kFrameHeaderBytes + header.length != bytes.size()) return;

    const std::lock_guard<std::mutex> guard(state.mutex);
    const MessageRow*                 row = state.map.row(header.message);
    if (row == nullptr || row->format.size() != header.length) return;

    PeerRecord* peer = nullptr;
    for (const std::unique_ptr<PeerRecord>& p : state.peers) {
        if (p->datagram == &socket && p->address.host == from.host && p->address.port == from.port) {
            peer = p.get();
            break;
        }
    }
    if (peer == nullptr) {
        if (!socket.takesPeers) return;
        auto record      = std::make_unique<PeerRecord>();
        record->datagram = &socket;
        record->address  = from;
        peer             = record.get();
        state.peers.push_back(std::move(record));
    }
    if (!peer->connected) return;

    if (peer->frames.size() >= static_cast<std::size_t>(kDatagramRing)) evictOldest(*peer);
    peer->frames.push_back(InFrame{.message  = header.message,
                                   .offset   = peer->arrivedBytes.size(),
                                   .length   = bytes.size(),
                                   .sequence = peer->nextSequence++,
                                   .at       = at});
    peer->arrivedBytes.insert(peer->arrivedBytes.end(), bytes.begin(), bytes.end());
    peer->arrivedTotal += bytes.size();
}

// Read every datagram waiting on every datagram socket the link holds.
void receiveDatagrams(LinkState& state) {
    for (DatagramRecord* socket : state.receiving) {
        for (;;) {
            Endpoint       from;
            const Transfer got = receiveDatagram(socket->socket.get(), state.datagramBuffer, from);
            if (got.status == Status::Ok) {
                takeDatagram(state, *socket, from,
                             std::span<const std::byte>(state.datagramBuffer.data(), got.bytes), steadyNow());
                continue;
            }
            // A datagram larger than any frame is dropped. Closed is Windows reporting, on the next receive,
            // that an earlier datagram from this socket reached a port nobody holds; the socket reads on.
            if (got.status == Status::Truncated || got.status == Status::Closed) continue;
            break;
        }
    }
}

// Send what a datagram peer owes, one frame per datagram, until its socket answers WouldBlock or nothing is
// left. A frame the OS refuses to send — larger than one datagram carries, or to an address it cannot
// reach — is dropped, and the frames after it still go.
void writeDatagrams(LinkState& state, PeerRecord& peer) {
    for (;;) {
        if (peer.sendingHead == peer.sending.size()) {
            const std::lock_guard<std::mutex> guard(state.mutex);
            peer.sending.clear();
            peer.sendingHead = 0;
            std::swap(peer.sending, peer.outgoing);
            peer.sendingLeft = peer.sending.size();
            if (peer.sending.empty()) return;
        }

        const std::span<const std::byte> left(peer.sending.data() + peer.sendingHead,
                                               peer.sending.size() - peer.sendingHead);
        const std::size_t                whole = kFrameHeaderBytes + readFrameHeader(left).length;
        const Transfer put = sendDatagram(peer.datagram->socket.get(), peer.address, left.first(whole));
        if (put.status == Status::WouldBlock) return;

        peer.sendingHead += whole;
        const std::lock_guard<std::mutex> guard(state.mutex);
        peer.sendingLeft = peer.sending.size() - peer.sendingHead;
    }
}

void servePeer(LinkState& state, PeerRecord& peer) {
    if (peer.streamGone) return;

    bool hangUp = false;
    {
        const std::lock_guard<std::mutex> guard(state.mutex);
        hangUp = peer.hangUp;
    }
    if (hangUp) {
        peer.handshaking = nullptr;
        peer.stream.reset();
        peer.streamGone = true;
        return;
    }

    if (peer.datagram != nullptr) {
        writeDatagrams(state, peer);
        return;
    }

    if (peer.handshaking != nullptr) {
        Status step = peer.handshaking->handshake(std::chrono::milliseconds{0});
        if (step == Status::WouldBlock && peer.handshaking->closed()) step = Status::Closed;
        if (step == Status::WouldBlock) return;
        if (step != Status::Ok) {
            markClosed(state, peer, step == Status::Untrusted ? Status::Untrusted : Status::Closed);
            return;
        }
        peer.handshaking = nullptr;
        const std::lock_guard<std::mutex> guard(state.mutex);
        peer.status    = Status::Ok;
        peer.connected = true;
    }

    readPeer(state, peer);
    if (!peer.streamGone) writePeer(state, peer);
}

// Take every connection waiting on every listener, each a new peer.
void acceptAll(LinkState& state) {
    for (ListenerRecord* listener : state.listening) {
        for (;;) {
            SocketHandle accepted;
            if (acceptStream(listener->socket.get(), accepted) != Status::Ok) break;

            auto record    = std::make_unique<PeerRecord>();
            record->socket = accepted;
            record->stream = std::make_unique<SocketStream>(accepted);
            if (listener->presenting) {
                Secured secured = tlsServer(std::move(record->stream), *listener->presenting);
                if (secured.status != Status::Ok) continue;
                record->handshaking = secured.stream.get();
                record->stream      = std::move(secured.stream);
                record->status      = Status::WouldBlock;
                record->connected   = false;
            }
            const std::lock_guard<std::mutex> guard(state.mutex);
            state.peers.push_back(std::move(record));
        }
    }
}

// The wake socket for read, every listener for read, every datagram socket for read and for write while a
// peer on it owes bytes, and every stream peer whose socket has something to wait for: read while it is not
// held, write while it owes bytes and its handshake is done.
void buildWaits(LinkState& state) {
    state.waits.clear();
    state.waitPeers.clear();
    state.waits.push_back(Waiting{.socket = state.waker->socket.get(), .forRead = true});

    const std::lock_guard<std::mutex> guard(state.mutex);
    state.listening.clear();
    for (const std::unique_ptr<ListenerRecord>& listener : state.listeners) {
        state.listening.push_back(listener.get());
        state.waits.push_back(Waiting{.socket = listener->socket.get(), .forRead = true});
    }
    state.receiving.clear();
    for (const std::unique_ptr<DatagramRecord>& socket : state.datagrams) {
        socket->owed = false;
        state.receiving.push_back(socket.get());
    }
    state.serving.clear();
    for (const std::unique_ptr<PeerRecord>& peer : state.peers) {
        state.serving.push_back(peer.get());
        const bool owes = peer->sendingHead < peer->sending.size() || !peer->outgoing.empty();
        if (peer->datagram != nullptr) {
            if (owes && !peer->streamGone && !peer->hangUp) peer->datagram->owed = true;
            continue;
        }
        if (peer->streamGone || !peer->socket.valid()) continue;
        const bool read  = !peer->held || peer->handshaking != nullptr;
        const bool write = owes && peer->handshaking == nullptr && !peer->hangUp;
        if (!read && !write) continue;
        state.waits.push_back(Waiting{.socket = peer->socket, .forRead = read, .forWrite = write});
        state.waitPeers.push_back(peer.get());
    }
    for (DatagramRecord* socket : state.receiving) {
        state.waits.push_back(Waiting{.socket = socket->socket.get(), .forRead = true, .forWrite = socket->owed});
    }
}

void run(LinkState& state) {
    for (;;) {
        buildWaits(state);
        (void)waitAny(state.waits, std::chrono::milliseconds{-1});
        state.waker->drain();

        // The last pass on the way out writes what the game sent before it destroyed the link.
        const bool stopping = state.stop.load(std::memory_order_acquire);
        if (!stopping) {
            acceptAll(state);
            receiveDatagrams(state);
        }
        {
            const std::lock_guard<std::mutex> guard(state.mutex);
            state.serving.clear();
            for (const std::unique_ptr<PeerRecord>& peer : state.peers) state.serving.push_back(peer.get());
        }
        for (PeerRecord* peer : state.serving) servePeer(state, *peer);
        if (stopping) return;
    }
}

// The wake socket and the thread, made the first time a transport answers Ok.
Status start(LinkState& state) {
    if (state.thread.joinable()) return Status::Ok;

    auto         waker = std::make_shared<Waker>();
    SocketHandle socket;
    if (const Status bound = bindDatagram(Endpoint{.host = kWakeHost, .port = 0}, socket); bound != Status::Ok) {
        return bound;
    }
    waker->socket = OwnedSocket(socket);
    if (const Status read = localPort(socket, waker->port); read != Status::Ok) return read;

    state.waker = std::move(waker);
    try {
        state.thread = std::thread([&state] { run(state); });
    } catch (const std::system_error&) {
        state.waker.reset();
        return Status::Other;
    }
    return Status::Ok;
}

Joined addPeer(LinkState& state, std::unique_ptr<PeerRecord> record) {
    int index = 0;
    {
        const std::lock_guard<std::mutex> guard(state.mutex);
        index = static_cast<int>(state.peers.size());
        state.peers.push_back(std::move(record));
    }
    state.poke();
    return Joined{.status = Status::Ok, .peer = index};
}

Joined addStream(LinkState& state, std::unique_ptr<Stream> stream, SocketHandle socket, Endpoint address) {
    if (const Status started = start(state); started != Status::Ok) return Joined{.status = started, .peer = -1};
    auto record     = std::make_unique<PeerRecord>();
    record->stream  = std::move(stream);
    record->socket  = socket;
    record->address = std::move(address);
    return addPeer(state, std::move(record));
}

Taken addListener(LinkState& state, const Endpoint& at, int backlog, std::optional<TlsServerConfig> presenting) {
    SocketHandle socket;
    if (const Status bound = listenStream(named(at), backlog, socket); bound != Status::Ok) {
        return Taken{.status = bound, .port = 0};
    }
    auto record    = std::make_unique<ListenerRecord>();
    record->socket = OwnedSocket(socket);
    record->presenting = std::move(presenting);

    std::uint16_t port = 0;
    if (const Status read = localPort(socket, port); read != Status::Ok) return Taken{.status = read, .port = 0};
    if (const Status started = start(state); started != Status::Ok) return Taken{.status = started, .port = 0};
    {
        const std::lock_guard<std::mutex> guard(state.mutex);
        state.listeners.push_back(std::move(record));
    }
    state.poke();
    return Taken{.status = Status::Ok, .port = port};
}

// Bind a datagram socket at `at` and add it to the sockets the link's thread reads. Answers the socket, or
// null with `status` saying why.
DatagramRecord* addDatagramSocket(LinkState& state, const Endpoint& at, bool takesPeers, Status& status,
                                  std::uint16_t* port) {
    SocketHandle socket;
    if (status = bindDatagram(at, socket); status != Status::Ok) return nullptr;
    auto record        = std::make_unique<DatagramRecord>();
    record->socket     = OwnedSocket(socket);
    record->takesPeers = takesPeers;
    if (!takesPeers) record->any = at.host;

    if (port != nullptr) {
        if (status = localPort(socket, *port); status != Status::Ok) return nullptr;
    }
    if (status = start(state); status != Status::Ok) return nullptr;

    DatagramRecord* added = record.get();
    {
        const std::lock_guard<std::mutex> guard(state.mutex);
        state.datagrams.push_back(std::move(record));
    }
    state.poke();
    return added;
}

// The dialing socket for a peer at `literal`: one per address family, bound on that family's every-interface
// address at a port the OS picks, made the first time a peer of that family needs it. One socket of one
// family cannot send to the other, and a socket of both would name an IPv4 sender in IPv6's form.
DatagramRecord* dialingSocket(LinkState& state, const Endpoint& literal, Status& status) {
    const std::string any = literal.host.find(':') == std::string::npos ? "0.0.0.0" : "::";
    // The game's thread is the only one that adds a socket, so it reads the list here without the lock.
    for (const std::unique_ptr<DatagramRecord>& socket : state.datagrams) {
        if (!socket->takesPeers && socket->any == any) {
            status = Status::Ok;
            return socket.get();
        }
    }
    return addDatagramSocket(state, Endpoint{.host = any, .port = 0}, false, status, nullptr);
}

// Move every frame of `message` out of `peer`'s queue into the game's taken frames, keeping the rest in
// order and their bytes packed.
void takeFrames(LinkState& state, int index, PeerRecord& peer, MessageId message) {
    std::size_t kept      = 0;
    std::size_t keptBytes = 0;
    for (std::size_t i = 0; i < peer.frames.size(); ++i) {
        InFrame&   frame = peer.frames[i];
        std::byte* bytes = peer.arrivedBytes.data() + frame.offset;
        if (frame.message == message) {
            state.taken.push_back(TakenFrame{.peer     = index,
                                        .offset   = state.takenBytes.size(),
                                        .length   = frame.length,
                                        .sequence = frame.sequence,
                                        .at       = frame.at});
            state.takenBytes.insert(state.takenBytes.end(), bytes, bytes + frame.length);
            peer.arrivedTotal -= frame.length;
            continue;
        }
        if (keptBytes != frame.offset) std::memmove(peer.arrivedBytes.data() + keptBytes, bytes, frame.length);
        frame.offset = keptBytes;
        keptBytes += frame.length;
        peer.frames[kept++] = frame;
    }
    peer.frames.resize(kept);
    peer.arrivedBytes.resize(keptBytes);
}

}  // namespace
}  // namespace detail

// ── Peer ────────────────────────────────────────────────────────────────────────────

bool Peer::connected() const noexcept {
    detail::LinkState&                state = *link_->state_;
    const std::lock_guard<std::mutex> guard(state.mutex);
    if (index_ < 0 || static_cast<std::size_t>(index_) >= state.peers.size()) return false;
    return state.peers[static_cast<std::size_t>(index_)]->connected;
}

Status Peer::status() const noexcept {
    detail::LinkState&                state = *link_->state_;
    const std::lock_guard<std::mutex> guard(state.mutex);
    if (index_ < 0 || static_cast<std::size_t>(index_) >= state.peers.size()) return Status::Closed;
    return state.peers[static_cast<std::size_t>(index_)]->status;
}

Endpoint Peer::address() const {
    detail::LinkState&                state = *link_->state_;
    const std::lock_guard<std::mutex> guard(state.mutex);
    if (index_ < 0 || static_cast<std::size_t>(index_) >= state.peers.size()) return Endpoint{};
    return state.peers[static_cast<std::size_t>(index_)]->address;
}

void Peer::close() {
    detail::LinkState& state = *link_->state_;
    {
        const std::lock_guard<std::mutex> guard(state.mutex);
        if (index_ < 0 || static_cast<std::size_t>(index_) >= state.peers.size()) return;
        detail::PeerRecord& peer = *state.peers[static_cast<std::size_t>(index_)];
        if (peer.hangUp) return;
        peer.hangUp    = true;
        peer.connected = false;
        peer.status    = Status::Closed;
    }
    state.poke();
}

// ── Link ────────────────────────────────────────────────────────────────────────────

Link::Link() : state_(std::make_unique<detail::LinkState>()) {}

Link::~Link() {
    if (state_->thread.joinable()) {
        state_->stop.store(true, std::memory_order_release);
        // The stop is seen in the pass this wake starts, whether or not a poke is already waiting.
        state_->waker->pending.store(false, std::memory_order_release);
        state_->poke();
        state_->thread.join();
    }
}

void Link::messages(const MessageMap& map) {
    const std::lock_guard<std::mutex> guard(state_->mutex);
    state_->map = map;
}

Joined Link::open(const Tcp& to) {
    const Endpoint address{.host = to.host, .port = to.port};
    SocketHandle   socket;
    if (const Status dialed = connectStream(address, to.timeout, socket); dialed != Status::Ok) {
        return Joined{.status = dialed, .peer = -1};
    }
    return detail::addStream(*state_, std::make_unique<SocketStream>(socket), socket, address);
}

Joined Link::open(const Tcp& to, const TlsClientConfig& accepting) {
    const Endpoint address{.host = to.host, .port = to.port};
    SocketHandle   socket;
    if (const Status dialed = connectStream(address, to.timeout, socket); dialed != Status::Ok) {
        return Joined{.status = dialed, .peer = -1};
    }

    TlsClientConfig trust = accepting;
    if (trust.hostname.empty()) trust.hostname = to.host;
    Secured secured = tlsClient(std::make_unique<SocketStream>(socket), trust);
    if (secured.status != Status::Ok) return Joined{.status = secured.status, .peer = -1};

    // The handshake gets the row's timeout to settle in.
    const auto deadline = std::chrono::steady_clock::now() + to.timeout;
    for (;;) {
        const auto now  = std::chrono::steady_clock::now();
        const auto left = now < deadline ? std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now)
                                         : std::chrono::milliseconds{0};

        const Status step = secured.stream->handshake(left);
        if (step == Status::Ok) break;
        if (step != Status::WouldBlock) return Joined{.status = step, .peer = -1};
        if (left == std::chrono::milliseconds{0}) return Joined{.status = Status::TimedOut, .peer = -1};
    }
    return detail::addStream(*state_, std::move(secured.stream), socket, address);
}

Joined Link::open(const InProcess& at) {
    auto end = std::make_unique<InProcessStream>();
    if (const Status joined = openInProcessStream(at.pair, *end); joined != Status::Ok) {
        return Joined{.status = joined, .peer = -1};
    }
    if (const Status started = detail::start(*state_); started != Status::Ok) {
        return Joined{.status = started, .peer = -1};
    }
    end->wakeOnArrival([waker = state_->waker] { waker->poke(); });
    return detail::addStream(*state_, std::move(end), SocketHandle{}, Endpoint{});
}

Joined Link::open(const Udp& to) {
    Endpoint literal;
    if (const Status found = resolveAddress(Endpoint{.host = to.host, .port = to.port}, literal);
        found != Status::Ok) {
        return Joined{.status = found, .peer = -1};
    }
    Status                  status  = Status::Other;
    detail::DatagramRecord* dialing = detail::dialingSocket(*state_, literal, status);
    if (dialing == nullptr) return Joined{.status = status, .peer = -1};

    auto record      = std::make_unique<detail::PeerRecord>();
    record->datagram = dialing;
    record->address  = std::move(literal);
    return detail::addPeer(*state_, std::move(record));
}

Taken Link::bind(const Endpoint& at) {
    Status        status = Status::Other;
    std::uint16_t port   = 0;
    if (detail::addDatagramSocket(*state_, detail::named(at), true, status, &port) == nullptr) {
        return Taken{.status = status, .port = 0};
    }
    return Taken{.status = Status::Ok, .port = port};
}

Taken Link::listen(const Endpoint& at, int backlog) { return detail::addListener(*state_, at, backlog, std::nullopt); }

Taken Link::listen(const Endpoint& at, const TlsServerConfig& presenting, int backlog) {
    return detail::addListener(*state_, at, backlog, presenting);
}

int Link::peerCount() const noexcept {
    const std::lock_guard<std::mutex> guard(state_->mutex);
    return static_cast<int>(state_->peers.size());
}

Status Link::sendBytes(int peer, MessageId id, const void* value, const void* type) {
    detail::LinkState& state = *state_;
    // The game's thread is the only one that changes the map, so it reads it here without the lock.
    const MessageRow* row = state.map.row(id);
    if (row == nullptr || row->format.type() != type) return Status::Undeclared;

    state.encoded.resize(kFrameHeaderBytes + row->format.size());
    const std::size_t                size = encodeFrame(id, row->format, value, state.encoded);
    const std::span<const std::byte> frame(state.encoded.data(), size);

    // Whether the frame fits within the peer's budget. A datagram peer's status is what its last send
    // answered.
    const auto fits = [&](detail::PeerRecord& p) {
        const bool room = p.outgoing.size() + p.sendingLeft + size <= kStreamBudget;
        if (p.datagram != nullptr) p.status = room ? Status::Ok : Status::WouldBlock;
        return room;
    };

    Status answer = Status::Ok;
    {
        const std::lock_guard<std::mutex> guard(state.mutex);
        if (peer >= 0) {
            if (static_cast<std::size_t>(peer) >= state.peers.size()) return Status::Closed;
            detail::PeerRecord& p = *state.peers[static_cast<std::size_t>(peer)];
            // A TLS peer whose handshake is running takes the frame, and it goes once the handshake settles.
            const bool settling = p.status == Status::WouldBlock && !p.hangUp;
            if (!p.connected && !settling) return Status::Closed;
            if (!fits(p)) return Status::WouldBlock;
            p.outgoing.insert(p.outgoing.end(), frame.begin(), frame.end());
        } else {
            bool reached = false;
            bool refused = false;
            for (const std::unique_ptr<detail::PeerRecord>& p : state.peers) {
                if (!p->connected) continue;
                reached = true;
                if (!fits(*p)) {
                    refused = true;
                    continue;
                }
                p->outgoing.insert(p->outgoing.end(), frame.begin(), frame.end());
            }
            if (!reached) return Status::Closed;
            if (refused) answer = Status::WouldBlock;
        }
    }
    state.poke();
    return answer;
}

std::span<const std::byte> Link::drain(int peer, MessageId id, const detail::ArrivedLayout& layout) {
    detail::LinkState& state = *state_;
    const MessageRow*  row   = state.map.row(id);
    if (row == nullptr || row->format.type() != layout.type) return {};

    state.taken.clear();
    state.takenBytes.clear();
    bool released = false;
    {
        const std::lock_guard<std::mutex> guard(state.mutex);
        std::size_t first = 0;
        std::size_t last  = state.peers.size();
        if (peer >= 0) {
            if (static_cast<std::size_t>(peer) >= state.peers.size()) return {};
            first = static_cast<std::size_t>(peer);
            last  = first + 1;
        }
        for (std::size_t i = first; i < last; ++i) {
            detail::PeerRecord& p = *state.peers[i];
            detail::takeFrames(state, static_cast<int>(i), p, id);
            if (p.held && p.arrivedTotal <= kStreamBudget) {
                p.held   = false;
                released = true;
            }
        }
    }
    if (released) state.poke();

    std::byte*  out   = state.storage[id].reserve(state.taken.size() * layout.size, layout.alignment);
    std::size_t count = 0;
    for (const detail::TakenFrame& frame : state.taken) {
        std::byte* arrived = out + count * layout.size;
        std::memcpy(arrived, layout.blank, layout.size);
        const std::span<const std::byte> bytes(state.takenBytes.data() + frame.offset, frame.length);
        if (!decodeFrame(row->format, bytes, arrived)) continue;
        std::memcpy(arrived + layout.peerOffset, &frame.peer, sizeof(frame.peer));
        std::memcpy(arrived + layout.sequenceOffset, &frame.sequence, sizeof(frame.sequence));
        std::memcpy(arrived + layout.atOffset, &frame.at, sizeof(frame.at));
        ++count;
    }
    return {out, count * layout.size};
}

}  // namespace retropp::net

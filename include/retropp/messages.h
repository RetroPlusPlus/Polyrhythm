#pragma once

// Messages — a game's own vocabulary, and the wire format of each message, declared field by field.
//
// A game names its messages as its own enum and declares, in a MessageMap, which struct each one carries
// and which of that struct's fields cross the wire, in the order they cross it. Each field travels as the
// bytes it holds in memory, with no padding between fields and no change of byte order, so every message
// has one fixed size on the wire.

#include "retropp/net.h"

#include <array>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace retropp::net {

// The wire form of a message: the byte a frame begins with. Games never handle these directly — every
// game-facing call is templated on the game's enum and casts here at the surface.
using MessageId = std::uint8_t;

// Capacity, not a filter: one map declares up to 256 messages, one per MessageId.
inline constexpr int kMaxMessages = 256;

// A frame is a header and then the message's fields. The header is the message's id (one byte) and the
// length of the fields (two bytes, least significant first), written the same on every machine.
inline constexpr std::size_t kFrameHeaderBytes = 3;

// The most bytes one message's fields may take on the wire: the largest length the header can carry.
inline constexpr std::size_t kMaxFrameBytes = 65535;

// The most bytes a link holds for one peer in each direction. A send that would take a peer's outgoing
// bytes past it answers WouldBlock. From a stream peer, messages that arrived and have not been read may
// hold more than this only by the frame being read when they reached it; past it, the link reads nothing
// more from that peer until the game drains its messages, so over TCP the sender is held by the
// connection's own window and nothing is lost. The largest frame fits well inside it.
inline constexpr std::size_t kStreamBudget = 128 * 1024;
static_assert(kFrameHeaderBytes + kMaxFrameBytes < kStreamBudget);

// The most messages a link holds from one datagram peer. A message that arrives while this many are waiting
// to be read pushes out the oldest of them, so a game that reads late reads the newest.
inline constexpr int kDatagramRing = 128;

// The constraint every message-keyed call places on its parameter: the game's own enum, or a plain
// integer id. The cast to MessageId happens at the call, never inside the platform.
template <typename M>
concept MessageLike = std::is_enum_v<M> || std::is_integral_v<M>;

template <MessageLike M>
[[nodiscard]] constexpr MessageId messageId(M m) noexcept {
    return static_cast<MessageId>(m);
}

namespace detail {

template <typename F>
struct IsWireField : std::bool_constant<std::is_arithmetic_v<F> || std::is_enum_v<F>> {};

template <typename E, std::size_t N>
struct IsWireField<std::array<E, N>> : IsWireField<E> {};

// One address per struct type, the same in every translation unit: what WireFormat::type answers.
template <typename T>
inline constexpr char kWireTypeTag = 0;

struct WireFormatBuilder;

}  // namespace detail

// A field that crosses the wire: an arithmetic type, bool, an enum, or a std::array of any of these,
// arrays of arrays included. A pointer or a struct is not one; a struct's fields are declared one by one.
template <typename F>
concept WireField = detail::IsWireField<F>::value;

// A struct a message carries: standard-layout, trivially copyable and default-constructible, so its fields
// are copied as bytes and a received one is built from a default value.
template <typename T>
concept WireStruct =
    std::is_standard_layout_v<T> && std::is_trivially_copyable_v<T> && std::is_default_constructible_v<T>;

// Where one field lies in its struct, and how many bytes it takes there and on the wire.
struct WireFieldSpec {
    std::size_t offset = 0;
    std::size_t width  = 0;
};

// A message's wire format: its fields, in the order they cross the wire, and the struct they belong to.
// Made by wire(); a default WireFormat has no fields and belongs to no struct.
class WireFormat {
public:
    WireFormat() = default;

    // The fields' bytes on the wire: the sum of their widths.
    [[nodiscard]] std::size_t size() const noexcept { return size_; }

    // The fields in the order they cross the wire, which is the order wire() named them.
    [[nodiscard]] std::span<const WireFieldSpec> fields() const noexcept { return fields_; }

    // The struct the fields belong to, as a tag: one address per struct type, the same in every
    // translation unit. Two formats of one struct answer the same tag.
    [[nodiscard]] const void* type() const noexcept { return type_; }

private:
    friend struct detail::WireFormatBuilder;

    std::vector<WireFieldSpec> fields_{};
    std::size_t                size_ = 0;
    const void*                type_ = nullptr;
};

namespace detail {

struct WireFormatBuilder {
    template <typename T>
    static WireFormat make(std::vector<WireFieldSpec> fields) {
        WireFormat format;
        for (const WireFieldSpec& field : fields) format.size_ += field.width;
        format.fields_ = std::move(fields);
        format.type_   = &kWireTypeTag<T>;
        return format;
    }
};

}  // namespace detail

// What wire() answers: the format, typed by the struct and its fields so a message row knows which
// struct it carries. kSize is the fields' bytes on the wire, known at compile time.
template <WireStruct T, WireField... F>
struct Wire {
    static constexpr std::size_t kSize = (std::size_t{0} + ... + sizeof(F));
    WireFormat format;
};

// Declare a message's wire format as the struct's fields, named in the order they cross the wire:
// wire(&Frame::role, &Frame::payload). Each field copies the bytes it holds in memory, so a struct's
// padding never crosses and its byte order is the machine's own. A field may be named in any order, not
// only the order it lies in the struct. A struct whose fields exceed kMaxFrameBytes is refused at compile
// time.
template <WireStruct T, WireField... F>
    requires(sizeof...(F) > 0)
[[nodiscard]] Wire<T, F...> wire(F T::*... fields) {
    static_assert(Wire<T, F...>::kSize <= kMaxFrameBytes, "a message's fields exceed kMaxFrameBytes");
    const T     probe{};
    const auto* base = reinterpret_cast<const std::byte*>(&probe);
    std::vector<WireFieldSpec> specs{WireFieldSpec{
        .offset = static_cast<std::size_t>(reinterpret_cast<const std::byte*>(&(probe.*fields)) - base),
        .width  = sizeof(F),
    }...};
    return Wire<T, F...>{.format = detail::WireFormatBuilder::make<T>(std::move(specs))};
}

// Declare a message that carries no fields: wire<Bye>(). Its frame is the header alone.
template <WireStruct T>
[[nodiscard]] Wire<T> wire() {
    return Wire<T>{.format = detail::WireFormatBuilder::make<T>({})};
}

// One row of a MessageMap: the game's message and its wire format. The braced form reads as the
// declaration itself: {Message::Ready, net::wire(&Ready::code)}.
struct MessageRow {
    MessageId  message = 0;
    WireFormat format{};

    template <MessageLike M, WireStruct T, WireField... F>
    MessageRow(M m, Wire<T, F...> w) : message(messageId(m)), format(std::move(w.format)) {}
};

// The game's whole vocabulary as one value: rows of (message ← its wire format). Build it declaratively,
// with declare(), or both. The map is a plain value the game owns — changing it is editing a copy, and a
// copy taken earlier keeps the rows it had. Each message has at most one row: declaring a message again
// replaces its format where the row stands, and the list form keeps the last row it is given for a
// message.
class MessageMap {
public:
    MessageMap() = default;
    MessageMap(std::initializer_list<MessageRow> rows);

    // Declare `m`'s wire format, replacing the row `m` already has.
    template <MessageLike M, WireStruct T, WireField... F>
    void declare(M m, Wire<T, F...> w) {
        declareId(messageId(m), std::move(w.format));
    }

    // Remove `m`'s row. A message with no row is undeclared.
    template <MessageLike M>
    void undeclare(M m) {
        undeclareId(messageId(m));
    }

    // Every row, in the order its message was first declared.
    [[nodiscard]] std::span<const MessageRow> rows() const noexcept { return rows_; }

    // The row for `id`, or nullptr when the message is undeclared.
    [[nodiscard]] const MessageRow* row(MessageId id) const noexcept;

    // The untemplated cores the templated calls above cast and forward to.
    void declareId(MessageId id, WireFormat format);
    void undeclareId(MessageId id);

private:
    std::vector<MessageRow> rows_;
};

// ── A link and its peers ────────────────────────────────────────────────────────────
// A Link carries the game's messages to the peers on the transports it is handed: a TCP stream it dials, a TCP port it
// listens on, one end of an in-process pair, a datagram peer at an address, or a UDP port it binds. Every peer, dialed
// or accepted, is in one map, indexed in the order it arrived. The game's tick sends to its peers and reads what
// arrived from them; the link moves the bytes on a thread of its own, so a send returns at once and a read takes what
// is already there. A link needs no window and no Platform.
//
// A link and its peers are used from one thread at a time, the game's. The link's thread never calls into
// the game.

// One message as it arrived: its fields, the peer that sent it, its place among everything that peer has
// delivered, and when its bytes were read.
template <WireStruct T>
struct Arrived {
    // The message's fields, copied into a default-constructed T. A member the wire format does not name
    // keeps its default.
    T value{};
    // The index of the peer that sent it.
    int peer = 0;
    // Its place in that peer's deliveries, counting every message: 0 for the first. This is the order the
    // peer's messages arrived in, which a game reads to order two different messages.
    std::uint64_t sequence = 0;
    // The instant the link read the bytes off the transport, on std::chrono::steady_clock — the clock
    // SteadyClock answers. Messages cut from one read share one instant.
    std::chrono::nanoseconds at{};
};

// What open answers: how the call went, and the new peer's index when it went Ok, -1 otherwise.
struct Joined {
    Status status = Status::Other;
    int    peer   = -1;
};

// What listen and bind answer: how the call went, and the port taken when it went Ok — the one the OS chose
// when the endpoint asked for port 0.
struct Taken {
    Status        status = Status::Other;
    std::uint16_t port   = 0;
};

// A datagram peer at an address: the row open is handed to make a peer this side speaks to first.
struct Udp {
    std::string   host{};
    std::uint16_t port = 0;
};

class Link;

namespace detail {

struct LinkState;

// How Arrived<T> lies in memory, which is what the untemplated drain needs to build a T's arrivals in
// storage the link owns.
struct ArrivedLayout {
    const void* type           = nullptr;  // the struct's tag, as WireFormat::type answers it
    const void* blank          = nullptr;  // a default-constructed Arrived<T>
    std::size_t size           = 0;
    std::size_t alignment      = 0;
    std::size_t peerOffset     = 0;
    std::size_t sequenceOffset = 0;
    std::size_t atOffset       = 0;
};

template <WireStruct T>
[[nodiscard]] const ArrivedLayout& arrivedLayout() noexcept {
    static_assert(std::is_standard_layout_v<Arrived<T>> && std::is_trivially_copyable_v<Arrived<T>>);
    static const Arrived<T>    blank{};
    static const ArrivedLayout layout{
        .type           = &kWireTypeTag<T>,
        .blank          = &blank,
        .size           = sizeof(Arrived<T>),
        .alignment      = alignof(Arrived<T>),
        .peerOffset     = offsetof(Arrived<T>, peer),
        .sequenceOffset = offsetof(Arrived<T>, sequence),
        .atOffset       = offsetof(Arrived<T>, at),
    };
    return layout;
}

}  // namespace detail

// One peer of a link, as a view of the link and the peer's index. An index with no peer behind it is a
// view of no peer: it is not connected, its status is Closed, a send answers Closed and nothing arrives
// from it.
class Peer {
public:
    // True while messages reach the peer and arrive from it. A peer reached over TLS is connected once its
    // handshake settles. A peer that closed, was hung up on, or refused the handshake stays not connected. A
    // datagram peer is connected from the moment it is a peer until it is hung up on; whether it still
    // answers is the game's to judge from what arrives.
    [[nodiscard]] bool connected() const noexcept;

    // For a stream peer: Ok while connected, WouldBlock while an accepted TLS peer's handshake is still
    // running, Untrusted when that handshake refused the peer's certificate, and Closed once the peer is
    // gone. For a datagram peer: what the last send to it answered, and Closed once it is hung up on.
    [[nodiscard]] Status status() const noexcept;

    // The endpoint a dialed stream peer was opened with. For a datagram peer, the literal address and port
    // its datagrams travel to and from — a host name on its row reads as the address it resolved to. Empty
    // for a peer accepted on a listening port and for one end of an in-process pair.
    [[nodiscard]] Endpoint address() const;

    [[nodiscard]] int index() const noexcept { return index_; }

    // Send `value` as `message` to this peer. What it answers is Link::send's answer for one peer. A
    // message sent to a TLS peer whose handshake is still running waits, and goes once it settles.
    template <MessageLike M, WireStruct T>
    Status send(M message, const T& value);

    // Every `message` that arrived from this peer since the last read, in order. The rest of what arrived
    // stays where it is. The span is valid until the next arrived of `message` on this link, through the
    // link or any of its peers.
    template <WireStruct T, MessageLike M>
    [[nodiscard]] std::span<const Arrived<T>> arrived(M message);

    // Hang up on this peer. It reads not connected at once and Closed from then on; what it delivered
    // before stays readable. A datagram peer is not told: the datagrams it sends from then on are dropped.
    void close();

private:
    friend class Link;

    Peer(Link* link, int index) noexcept : link_(link), index_(index) {}

    Link* link_  = nullptr;
    int   index_ = -1;
};

class Link {
public:
    Link();
    ~Link();

    Link(const Link&)            = delete;
    Link& operator=(const Link&) = delete;
    Link(Link&&)                 = delete;
    Link& operator=(Link&&)      = delete;

    // The vocabulary, replaced wholesale: a copy of `map` is what the link sends and reads from here on.
    // A message that arrives undeclared, or whose length is not its row's, is dropped, and the messages
    // after it arrive as sent.
    void messages(const MessageMap& map);

    // Dial a TCP stream and make its far end a peer. The dial waits at most the row's timeout. A dial that
    // does not answer Ok makes no peer.
    [[nodiscard]] Joined open(const Tcp& to);

    // Dial a TCP stream, bring TLS up over it and make its far end a peer once the handshake settles,
    // within the row's timeout for each. An empty `accepting.hostname` takes the row's host. Untrusted when
    // the peer's certificate is not one `accepting` accepts.
    [[nodiscard]] Joined open(const Tcp& to, const TlsClientConfig& accepting);

    // Take one end of an in-process pair and make the far end a peer. Refused when both ends of the name
    // are taken.
    [[nodiscard]] Joined open(const InProcess& at);

    // Make a datagram peer at `to`. Its host is resolved once, here, and the peer's address is the literal
    // it resolved to. The link sends to the peer from a datagram socket of its own, on a port the OS picks,
    // and a datagram reaching that socket is the peer's only when it comes from exactly the peer's address
    // and port; any other is dropped. Unreachable when the host does not resolve.
    [[nodiscard]] Joined open(const Udp& to);

    // Listen on a TCP port; whoever dials in is a peer. A link may listen on several ports.
    [[nodiscard]] Taken listen(const Endpoint& at, int backlog = 16);

    // Listen on a TCP port and present `presenting`'s identity over TLS to whoever dials in. An accepted
    // peer reads WouldBlock until its handshake settles.
    [[nodiscard]] Taken listen(const Endpoint& at, const TlsServerConfig& presenting, int backlog = 16);

    // Bind a UDP port; whoever sends it a declared message is a peer from that datagram on, with the
    // address it sent from. A link may bind several ports.
    [[nodiscard]] Taken bind(const Endpoint& at);

    // One past the index of the last peer. A peer keeps its index for the link's life, closed or not.
    [[nodiscard]] int peerCount() const noexcept;

    [[nodiscard]] Peer peer(int index) noexcept { return Peer(this, index); }

    // Send `value` as `message` to every connected peer. Ok when every connected peer took it. WouldBlock
    // when a peer's outgoing bytes have no room for it within kStreamBudget; the peers with room took it.
    // Closed when no peer is connected. Undeclared when the message is not in the map, or its row declares
    // another struct than T, and nothing was sent.
    template <MessageLike M, WireStruct T>
    Status send(M message, const T& value) {
        return sendBytes(-1, messageId(message), &value, &detail::kWireTypeTag<T>);
    }

    // Every `message` that arrived from every peer since the last read, peer by peer in index order and in
    // arrival order within a peer; each names its peer. The rest of what arrived stays where it is. Nothing,
    // when the message is undeclared or its row declares another struct than T. The span is valid until the
    // next arrived of `message` on this link, through the link or any of its peers.
    template <WireStruct T, MessageLike M>
    [[nodiscard]] std::span<const Arrived<T>> arrived(M message) {
        return arrivedFrom<T>(-1, messageId(message));
    }

    // The untemplated cores the templated calls above cast and forward to. They are public because the
    // templates are compiled in the game's code. `peer` is a peer's index, or -1 for every peer.
    Status sendBytes(int peer, MessageId id, const void* value, const void* type);
    std::span<const std::byte> drain(int peer, MessageId id, const detail::ArrivedLayout& layout);

private:
    friend class Peer;

    template <WireStruct T>
    std::span<const Arrived<T>> arrivedFrom(int peer, MessageId id) {
        const std::span<const std::byte> bytes = drain(peer, id, detail::arrivedLayout<T>());
        return {reinterpret_cast<const Arrived<T>*>(bytes.data()), bytes.size() / sizeof(Arrived<T>)};
    }

    std::unique_ptr<detail::LinkState> state_;
};

template <MessageLike M, WireStruct T>
Status Peer::send(M message, const T& value) {
    if (index_ < 0) return Status::Closed;
    return link_->sendBytes(index_, messageId(message), &value, &detail::kWireTypeTag<T>);
}

template <WireStruct T, MessageLike M>
std::span<const Arrived<T>> Peer::arrived(M message) {
    if (index_ < 0) return {};
    return link_->arrivedFrom<T>(index_, messageId(message));
}

}  // namespace retropp::net

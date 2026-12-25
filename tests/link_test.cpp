// A link and its peers, as a game reaches them through <retropp/messages.h>: messages declared in a map,
// carried to the peers on an in-process pair, a loopback TCP stream or TLS over one, and read back in the
// order they arrived.
//
// Every listener binds 127.0.0.1 port 0 and reads back the port the OS chose, so jobs running side by side
// never meet on a fixed number. A link carries its messages on a thread of its own, so every read here waits
// for what it expects, bounded by kLiveness; nothing here asserts how fast a message crosses.

#include "retropp/messages.h"

// The public header brings no OS socket header with it.
#if defined(AF_INET) || defined(SOCK_STREAM) || defined(_WINSOCK2API_)
#error "retropp/messages.h pulled an OS socket header into this translation unit"
#endif

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace std::chrono_literals;

namespace net = retropp::net;

constexpr auto kSettle   = 5000ms;
constexpr auto kLiveness = 60000ms;
constexpr auto kPassword = "retropp-test";

// The test's own vocabulary. Extra is id 5.
enum class Message : std::uint8_t { Frame, Ready, Seat, Roster, Blob, Extra };

struct LinkFrame {
    std::uint8_t  role          = 0;
    std::uint8_t  protocolState = 0;
    std::uint8_t  payload       = 0;
    std::uint16_t sequence      = 0;

    bool operator==(const LinkFrame&) const = default;
};

struct Ready {
    std::uint8_t code = 0;
};

struct Seat {
    std::uint8_t seat = 0;
};

struct Roster {
    std::array<std::uint8_t, 4> seats{};
};

struct Blob {
    std::uint32_t                   index = 0;
    std::array<std::uint8_t, 1020> bytes{};
};

struct Extra {
    std::uint8_t value = 0;
};

// Three bytes where the other end declares Frame as five.
struct ShortFrame {
    std::uint8_t a = 0;
    std::uint8_t b = 0;
    std::uint8_t c = 0;
};

net::Wire<LinkFrame, std::uint8_t, std::uint8_t, std::uint8_t, std::uint16_t> frameWire() {
    return net::wire(&LinkFrame::role, &LinkFrame::protocolState, &LinkFrame::payload, &LinkFrame::sequence);
}

// Every message but Extra.
net::MessageMap theMap() {
    return net::MessageMap{
        {Message::Frame, frameWire()},
        {Message::Ready, net::wire(&Ready::code)},
        {Message::Seat, net::wire(&Seat::seat)},
        {Message::Roster, net::wire(&Roster::seats)},
        {Message::Blob, net::wire(&Blob::index, &Blob::bytes)},
    };
}

// A rising pattern folded with the frame's index, so a frame read in another's place is different bytes.
Blob blobAt(std::uint32_t index) {
    Blob blob{.index = index, .bytes = {}};
    for (std::size_t i = 0; i < blob.bytes.size(); ++i) {
        blob.bytes[i] = static_cast<std::uint8_t>((i * 7 + 1 + index * 13) & 0xFF);
    }
    return blob;
}

std::vector<std::byte> readFixture(const std::string& name) {
    const std::string path = std::string(RETROPP_FIXTURES_DIR) + "/tls/" + name;
    std::ifstream     file(path, std::ios::binary);
    if (!file) return {};

    std::istreambuf_iterator<char> begin(file);
    std::istreambuf_iterator<char> end;
    const std::vector<char>        raw(begin, end);

    std::vector<std::byte> bytes(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        bytes[i] = static_cast<std::byte>(static_cast<unsigned char>(raw[i]));
    }
    return bytes;
}

// Checks `done` until it answers true or `bound` passes. Answers what it last answered.
bool waitUntil(const std::function<bool()>& done, std::chrono::milliseconds bound = kLiveness) {
    const auto deadline = std::chrono::steady_clock::now() + bound;
    for (;;) {
        if (done()) return true;
        if (std::chrono::steady_clock::now() >= deadline) return false;
        std::this_thread::sleep_for(1ms);
    }
}

// Drains `message` from every peer of `link` until `count` have arrived or `bound` passes, keeping each one.
template <typename T>
std::vector<net::Arrived<T>> collect(net::Link& link, Message message, std::size_t count,
                                     std::chrono::milliseconds bound = kLiveness) {
    std::vector<net::Arrived<T>> got;
    (void)waitUntil(
        [&] {
            for (const net::Arrived<T>& a : link.arrived<T>(message)) got.push_back(a);
            return got.size() >= count;
        },
        bound);
    return got;
}

// Two links joined over one named in-process pair, each holding the other as peer 0.
struct Pair {
    std::unique_ptr<net::Link> a = std::make_unique<net::Link>();
    std::unique_ptr<net::Link> b = std::make_unique<net::Link>();
};

Pair joinedPair(const char* name, const net::MessageMap& map) {
    Pair pair;
    pair.a->messages(map);
    pair.b->messages(map);
    const net::Joined a = pair.a->open(net::InProcess{.pair = name});
    const net::Joined b = pair.b->open(net::InProcess{.pair = name});
    EXPECT_EQ(a.status, net::Status::Ok);
    EXPECT_EQ(b.status, net::Status::Ok);
    EXPECT_EQ(a.peer, 0);
    EXPECT_EQ(b.peer, 0);
    return pair;
}

// A link listening on the loopback, and `clients` links that dialed it one after another, each joined
// before the next dials, so the server holds client n as peer n.
struct Room {
    std::unique_ptr<net::Link>              server = std::make_unique<net::Link>();
    std::vector<std::unique_ptr<net::Link>> clients;
    std::uint16_t                           port = 0;
};

Room openRoom(int clients) {
    Room room;
    room.server->messages(theMap());
    const net::Taken taken = room.server->listen({.host = "127.0.0.1", .port = 0});
    EXPECT_EQ(taken.status, net::Status::Ok);
    EXPECT_NE(taken.port, 0);
    room.port = taken.port;
    for (int n = 0; n < clients; ++n) {
        auto client = std::make_unique<net::Link>();
        client->messages(theMap());
        const net::Joined joined = client->open(net::Tcp{.host = "127.0.0.1", .port = room.port});
        EXPECT_EQ(joined.status, net::Status::Ok);
        EXPECT_EQ(joined.peer, 0);
        EXPECT_TRUE(waitUntil([&] { return room.server->peerCount() == n + 1; }));
        room.clients.push_back(std::move(client));
    }
    return room;
}

TEST(NetLink, AMessageSentOnOneEndArrivesOnTheOther) {
    Pair pair = joinedPair("net link pair", theMap());

    const LinkFrame sent{.role = 0x29, .protocolState = 0x02, .payload = 0x7A, .sequence = 0x1234};
    EXPECT_EQ(pair.a->send(Message::Frame, sent), net::Status::Ok);

    const std::vector<net::Arrived<LinkFrame>> got = collect<LinkFrame>(*pair.b, Message::Frame, 1);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].value, sent);
    EXPECT_EQ(got[0].peer, 0);
    EXPECT_EQ(got[0].sequence, 0u);
}

TEST(NetLink, FramesArriveInOrderAndTheirSequenceCounts) {
    Pair pair = joinedPair("net link order", theMap());

    const auto before = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch());
    for (int i = 0; i < 100; ++i) {
        const LinkFrame frame{.role          = 0,
                              .protocolState = 0,
                              .payload       = static_cast<std::uint8_t>((i * 7 + 1) & 0xFF),
                              .sequence      = static_cast<std::uint16_t>(i)};
        ASSERT_EQ(pair.a->send(Message::Frame, frame), net::Status::Ok);
    }

    const std::vector<net::Arrived<LinkFrame>> got = collect<LinkFrame>(*pair.b, Message::Frame, 100);
    ASSERT_EQ(got.size(), 100u);
    for (std::size_t i = 0; i < got.size(); ++i) {
        EXPECT_EQ(got[i].value.payload, static_cast<std::uint8_t>((i * 7 + 1) & 0xFF)) << "frame " << i;
        EXPECT_EQ(got[i].value.sequence, i) << "frame " << i;
        EXPECT_EQ(got[i].sequence, i) << "frame " << i;
        EXPECT_GE(got[i].at, before) << "frame " << i;
        if (i > 0) EXPECT_GE(got[i].at, got[i - 1].at) << "frame " << i;
    }
}

TEST(NetLink, TwoMessagesKeepTheirOrderInTheSequence) {
    Pair pair = joinedPair("net link two messages", theMap());

    const LinkFrame first{.role = 1, .protocolState = 2, .payload = 3, .sequence = 0x0A0B};
    const LinkFrame second{.role = 4, .protocolState = 5, .payload = 6, .sequence = 0x0C0D};
    ASSERT_EQ(pair.a->send(Message::Ready, Ready{.code = 1}), net::Status::Ok);
    ASSERT_EQ(pair.a->send(Message::Frame, first), net::Status::Ok);
    ASSERT_EQ(pair.a->send(Message::Ready, Ready{.code = 2}), net::Status::Ok);
    ASSERT_EQ(pair.a->send(Message::Frame, second), net::Status::Ok);

    const std::vector<net::Arrived<Ready>>     readies = collect<Ready>(*pair.b, Message::Ready, 2);
    const std::vector<net::Arrived<LinkFrame>> frames  = collect<LinkFrame>(*pair.b, Message::Frame, 2);
    ASSERT_EQ(readies.size(), 2u);
    ASSERT_EQ(frames.size(), 2u);
    EXPECT_EQ(readies[0].value.code, 1);
    EXPECT_EQ(readies[1].value.code, 2);
    EXPECT_EQ(readies[0].sequence, 0u);
    EXPECT_EQ(readies[1].sequence, 2u);
    EXPECT_EQ(frames[0].value, first);
    EXPECT_EQ(frames[1].value, second);
    EXPECT_EQ(frames[0].sequence, 1u);
    EXPECT_EQ(frames[1].sequence, 3u);
}

TEST(NetLink, AnUndeclaredMessageIsDroppedAndTheStreamStaysInStep) {
    net::Link a;
    net::Link b;
    a.messages(net::MessageMap{{Message::Extra, net::wire(&Extra::value)}, {Message::Frame, frameWire()}});
    b.messages(net::MessageMap{{Message::Frame, frameWire()}});
    ASSERT_EQ(a.open(net::InProcess{.pair = "net link undeclared"}).status, net::Status::Ok);
    ASSERT_EQ(b.open(net::InProcess{.pair = "net link undeclared"}).status, net::Status::Ok);

    const LinkFrame sent{.role = 0x11, .protocolState = 0x22, .payload = 0x33, .sequence = 0x4455};
    ASSERT_EQ(a.send(Message::Extra, Extra{.value = 9}), net::Status::Ok);
    ASSERT_EQ(a.send(Message::Frame, sent), net::Status::Ok);

    const std::vector<net::Arrived<LinkFrame>> got = collect<LinkFrame>(b, Message::Frame, 1);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].value, sent);
    EXPECT_TRUE(b.arrived<Extra>(Message::Extra).empty());
}

TEST(NetLink, AFrameWhoseLengthDisagreesIsDropped) {
    net::Link a;
    net::Link b;
    a.messages(net::MessageMap{{Message::Frame, frameWire()}, {Message::Ready, net::wire(&Ready::code)}});
    b.messages(net::MessageMap{
        {Message::Frame, net::wire(&ShortFrame::a, &ShortFrame::b, &ShortFrame::c)},
        {Message::Ready, net::wire(&Ready::code)},
    });
    ASSERT_EQ(a.open(net::InProcess{.pair = "net link length"}).status, net::Status::Ok);
    ASSERT_EQ(b.open(net::InProcess{.pair = "net link length"}).status, net::Status::Ok);

    ASSERT_EQ(a.send(Message::Frame, LinkFrame{.role = 1, .protocolState = 2, .payload = 3, .sequence = 4}),
              net::Status::Ok);
    ASSERT_EQ(a.send(Message::Ready, Ready{.code = 0x5A}), net::Status::Ok);

    const std::vector<net::Arrived<Ready>> readies = collect<Ready>(b, Message::Ready, 1);
    ASSERT_EQ(readies.size(), 1u);
    EXPECT_EQ(readies[0].value.code, 0x5A);
    EXPECT_TRUE(b.arrived<ShortFrame>(Message::Frame).empty());
}

TEST(NetLink, SendOfAnUndeclaredMessageAnswersUndeclared) {
    Pair pair = joinedPair("net link send undeclared", theMap());

    EXPECT_EQ(pair.a->send(Message::Extra, Extra{}), net::Status::Undeclared);
    EXPECT_EQ(pair.a->send(Message::Frame, Ready{}), net::Status::Undeclared);

    const LinkFrame sent{.role = 7, .protocolState = 8, .payload = 9, .sequence = 10};
    ASSERT_EQ(pair.a->send(Message::Frame, sent), net::Status::Ok);
    // The frame has arrived once the typed drain finds it; the drain under the wrong type, made first,
    // reads nothing and leaves it there.
    bool wrongTypeReadSomething = false;
    std::vector<net::Arrived<LinkFrame>> got;
    ASSERT_TRUE(waitUntil([&] {
        if (!pair.b->arrived<Ready>(Message::Frame).empty()) wrongTypeReadSomething = true;
        for (const net::Arrived<LinkFrame>& a : pair.b->arrived<LinkFrame>(Message::Frame)) got.push_back(a);
        return !got.empty();
    }));
    EXPECT_FALSE(wrongTypeReadSomething);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].value, sent);

    net::Link unmapped;
    EXPECT_EQ(unmapped.send(Message::Frame, sent), net::Status::Undeclared);
}

TEST(NetLink, ALinkWithNoPeerAnswersClosed) {
    net::Link link;
    link.messages(theMap());

    EXPECT_EQ(link.send(Message::Frame, LinkFrame{}), net::Status::Closed);
    EXPECT_EQ(link.peerCount(), 0);
    EXPECT_FALSE(link.peer(0).connected());
    EXPECT_EQ(link.peer(0).status(), net::Status::Closed);
    EXPECT_TRUE(link.peer(0).arrived<LinkFrame>(Message::Frame).empty());
}

TEST(NetLink, AListenerMakesAPeerOfWhoeverDialsIn) {
    Room room = openRoom(3);
    ASSERT_EQ(room.server->peerCount(), 3);

    for (std::size_t n = 0; n < room.clients.size(); ++n) {
        ASSERT_EQ(room.clients[n]->send(Message::Seat, Seat{.seat = static_cast<std::uint8_t>(10 + n)}),
                  net::Status::Ok);
    }
    const std::vector<net::Arrived<Seat>> seats = collect<Seat>(*room.server, Message::Seat, 3);
    ASSERT_EQ(seats.size(), 3u);

    std::set<std::pair<int, int>> pairs;
    for (const net::Arrived<Seat>& s : seats) pairs.emplace(s.peer, s.value.seat);
    const std::set<std::pair<int, int>> want{{0, 10}, {1, 11}, {2, 12}};
    EXPECT_EQ(pairs, want);
}

TEST(NetLink, TheLinkLevelSendReachesEveryPeerAndAPeersSendReachesOne) {
    Room room = openRoom(3);

    const Roster roster{.seats = {0x10, 0x21, 0x32, 0x43}};
    ASSERT_EQ(room.server->send(Message::Roster, roster), net::Status::Ok);
    for (std::size_t n = 0; n < room.clients.size(); ++n) {
        const std::vector<net::Arrived<Roster>> got = collect<Roster>(*room.clients[n], Message::Roster, 1);
        ASSERT_EQ(got.size(), 1u) << "client " << n;
        EXPECT_EQ(got[0].value.seats, roster.seats) << "client " << n;
    }

    ASSERT_EQ(room.server->peer(1).send(Message::Seat, Seat{.seat = 1}), net::Status::Ok);
    const std::vector<net::Arrived<Seat>> reached = collect<Seat>(*room.clients[1], Message::Seat, 1);
    ASSERT_EQ(reached.size(), 1u);
    EXPECT_EQ(reached[0].value.seat, 1);
    // Anything sent to the others would have left in the same wake as the one that arrived.
    std::this_thread::sleep_for(250ms);
    EXPECT_TRUE(room.clients[0]->arrived<Seat>(Message::Seat).empty());
    EXPECT_TRUE(room.clients[2]->arrived<Seat>(Message::Seat).empty());
}

TEST(NetLink, AClosedPeerReadsClosedAndKeepsWhatItDelivered) {
    Room room = openRoom(2);

    const LinkFrame sent{.role = 3, .protocolState = 1, .payload = 4, .sequence = 0x0105};
    ASSERT_EQ(room.clients[1]->send(Message::Frame, sent), net::Status::Ok);
    room.clients[1].reset();

    ASSERT_TRUE(waitUntil([&] { return !room.server->peer(1).connected(); }));
    EXPECT_EQ(room.server->peer(1).status(), net::Status::Closed);
    EXPECT_EQ(room.server->peerCount(), 2);
    EXPECT_EQ(room.server->peer(1).send(Message::Frame, sent), net::Status::Closed);

    const std::vector<net::Arrived<LinkFrame>> got = collect<LinkFrame>(*room.server, Message::Frame, 1);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].value, sent);
    EXPECT_EQ(got[0].peer, 1);
}

TEST(NetLink, ThePeerThatIsHungUpOnReadsClosed) {
    Room room = openRoom(2);
    ASSERT_TRUE(room.clients[1]->peer(0).connected());

    room.server->peer(1).close();
    EXPECT_FALSE(room.server->peer(1).connected());

    ASSERT_TRUE(waitUntil([&] { return !room.clients[1]->peer(0).connected(); }));
    EXPECT_EQ(room.clients[1]->peer(0).status(), net::Status::Closed);
    EXPECT_TRUE(room.clients[0]->peer(0).connected());
}

TEST(NetLink, BackpressureHoldsTheSenderAndLosesNothing) {
    Room room = openRoom(1);
    net::Link& sender = *room.clients[0];

    // The sender is held once a WouldBlock lasts: the link's own thread writes what a send queued, so a
    // WouldBlock that clears within kHeld was the thread catching up, and one that lasts is the receiving
    // side's window closed.
    constexpr auto          kHeld   = 1000ms;
    constexpr std::size_t   kBound  = std::size_t{64} * 1024 * 1024;
    constexpr std::size_t   kFrame  = net::kFrameHeaderBytes + sizeof(std::uint32_t) + 1020;
    std::uint32_t           sentOk  = 0;
    bool                    held    = false;
    std::optional<std::chrono::steady_clock::time_point> blockedSince;
    while (static_cast<std::size_t>(sentOk) * kFrame < kBound) {
        const net::Status put = sender.send(Message::Blob, blobAt(sentOk));
        if (put == net::Status::Ok) {
            ++sentOk;
            blockedSince.reset();
            continue;
        }
        ASSERT_EQ(put, net::Status::WouldBlock);
        const auto now = std::chrono::steady_clock::now();
        if (!blockedSince) blockedSince = now;
        if (now - *blockedSince >= kHeld) {
            held = true;
            break;
        }
        std::this_thread::sleep_for(1ms);
    }
    ASSERT_TRUE(held) << "64 MiB went out without the sender being held";

    const std::vector<net::Arrived<Blob>> got = collect<Blob>(*room.server, Message::Blob, sentOk);
    ASSERT_EQ(got.size(), static_cast<std::size_t>(sentOk));
    for (std::uint32_t i = 0; i < sentOk; ++i) {
        ASSERT_EQ(got[i].value.index, i) << "frame " << i;
        ASSERT_EQ(got[i].value.bytes, blobAt(i).bytes) << "frame " << i;
    }
    EXPECT_EQ(sender.send(Message::Blob, blobAt(sentOk)), net::Status::Ok);
}

TEST(NetLink, AMapResubmittedWholesaleTakesEffect) {
    const net::MessageMap frameOnly{{Message::Frame, frameWire()}};
    const net::MessageMap withReady{{Message::Frame, frameWire()}, {Message::Ready, net::wire(&Ready::code)}};
    Pair pair = joinedPair("net link resubmit", frameOnly);

    ASSERT_EQ(pair.a->send(Message::Frame, LinkFrame{.role = 1, .protocolState = 0, .payload = 0, .sequence = 0}),
              net::Status::Ok);
    EXPECT_EQ(collect<LinkFrame>(*pair.b, Message::Frame, 1).size(), 1u);
    EXPECT_EQ(pair.a->send(Message::Ready, Ready{.code = 3}), net::Status::Undeclared);

    pair.a->messages(withReady);
    pair.b->messages(withReady);
    ASSERT_EQ(pair.a->send(Message::Ready, Ready{.code = 3}), net::Status::Ok);
    const std::vector<net::Arrived<Ready>> got = collect<Ready>(*pair.b, Message::Ready, 1);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].value.code, 3);
}

TEST(NetLink, ATlsPeerSettlesAndCarriesAMessageEachWay) {
#if defined(__ANDROID__)
    GTEST_SKIP() << "TLS on Android answers Status::Other at every call; there is no stream to secure.";
#endif
    const std::vector<std::byte> identity = readFixture("loopback.p12");
    const std::vector<std::byte> pinned   = readFixture("loopback-cert.der");
    ASSERT_FALSE(identity.empty());
    ASSERT_FALSE(pinned.empty());

    net::Link server;
    server.messages(theMap());
    const net::Taken taken = server.listen({.host = "127.0.0.1", .port = 0},
                                           net::TlsServerConfig{.identity = identity, .password = kPassword});
    ASSERT_EQ(taken.status, net::Status::Ok);

    net::Link client;
    client.messages(theMap());
    const net::Joined joined = client.open(net::Tcp{.host = "127.0.0.1", .port = taken.port, .timeout = kSettle},
                                           net::TlsClientConfig{.hostname = "localhost", .pinned = {pinned}});
    ASSERT_EQ(joined.status, net::Status::Ok);
    EXPECT_EQ(joined.peer, 0);
    EXPECT_TRUE(client.peer(0).connected());

    ASSERT_TRUE(waitUntil([&] { return server.peer(0).connected(); }));
    EXPECT_EQ(server.peer(0).status(), net::Status::Ok);

    const LinkFrame there{.role = 1, .protocolState = 2, .payload = 3, .sequence = 0x0405};
    const LinkFrame back{.role = 6, .protocolState = 7, .payload = 8, .sequence = 0x090A};
    ASSERT_EQ(client.send(Message::Frame, there), net::Status::Ok);
    const std::vector<net::Arrived<LinkFrame>> atServer = collect<LinkFrame>(server, Message::Frame, 1);
    ASSERT_EQ(atServer.size(), 1u);
    EXPECT_EQ(atServer[0].value, there);

    ASSERT_EQ(server.send(Message::Frame, back), net::Status::Ok);
    const std::vector<net::Arrived<LinkFrame>> atClient = collect<LinkFrame>(client, Message::Frame, 1);
    ASSERT_EQ(atClient.size(), 1u);
    EXPECT_EQ(atClient[0].value, back);
}

TEST(NetLink, ATlsPeerThatPresentsAnUnpinnedCertificateIsUntrusted) {
#if defined(__ANDROID__)
    GTEST_SKIP() << "TLS on Android answers Status::Other at every call; there is no stream to secure.";
#endif
    const std::vector<std::byte> identity = readFixture("other.p12");
    const std::vector<std::byte> pinned   = readFixture("loopback-cert.der");
    ASSERT_FALSE(identity.empty());
    ASSERT_FALSE(pinned.empty());

    net::Link server;
    server.messages(theMap());
    const net::Taken taken = server.listen({.host = "127.0.0.1", .port = 0},
                                           net::TlsServerConfig{.identity = identity, .password = kPassword});
    ASSERT_EQ(taken.status, net::Status::Ok);

    net::Link client;
    client.messages(theMap());
    const net::Joined joined = client.open(net::Tcp{.host = "127.0.0.1", .port = taken.port, .timeout = kSettle},
                                           net::TlsClientConfig{.hostname = "localhost", .pinned = {pinned}});
    EXPECT_EQ(joined.status, net::Status::Untrusted);
    EXPECT_EQ(joined.peer, -1);
    EXPECT_EQ(client.peerCount(), 0);

    // The server's handshake may settle before the client judges the certificate — TLS 1.3 lets a server
    // finish its side first — so the server's peer can read connected until the refusing client hangs up.
    // Either way it ends refused or closed, and not connected.
    ASSERT_TRUE(waitUntil([&] { return server.peerCount() == 1; }));
    ASSERT_TRUE(waitUntil([&] {
        const net::Status status = server.peer(0).status();
        return status == net::Status::Closed || status == net::Status::Untrusted;
    }));
    EXPECT_FALSE(server.peer(0).connected());
}

TEST(NetLink, AnAcceptedTlsPeerIsNotConnectedUntilItsHandshakeSettles) {
#if defined(__ANDROID__)
    GTEST_SKIP() << "TLS on Android answers Status::Other at every call; there is no stream to secure.";
#endif
    const std::vector<std::byte> identity = readFixture("loopback.p12");
    ASSERT_FALSE(identity.empty());

    net::Link server;
    server.messages(theMap());
    const net::Taken taken = server.listen({.host = "127.0.0.1", .port = 0},
                                           net::TlsServerConfig{.identity = identity, .password = kPassword});
    ASSERT_EQ(taken.status, net::Status::Ok);

    net::Opened plain = net::open(net::Tcp{.host = "127.0.0.1", .port = taken.port});
    ASSERT_EQ(plain.status, net::Status::Ok);
    ASSERT_TRUE(waitUntil([&] { return server.peerCount() == 1; }));
    for (int i = 0; i < 20; ++i) {
        EXPECT_FALSE(server.peer(0).connected()) << "read " << i;
        EXPECT_EQ(server.peer(0).status(), net::Status::WouldBlock) << "read " << i;
        std::this_thread::sleep_for(10ms);
    }

    plain.stream.reset();
    ASSERT_TRUE(waitUntil([&] { return server.peer(0).status() == net::Status::Closed; }));
    EXPECT_FALSE(server.peer(0).connected());
}

TEST(NetLink, APeerIndexWithNoPeerBehindItIsNoPeer) {
    Pair pair = joinedPair("net link no peer", theMap());

    for (const int index : {5, -1}) {
        net::Peer none = pair.a->peer(index);
        EXPECT_FALSE(none.connected()) << index;
        EXPECT_EQ(none.status(), net::Status::Closed) << index;
        EXPECT_EQ(none.send(Message::Frame, LinkFrame{}), net::Status::Closed) << index;
        EXPECT_TRUE(none.arrived<LinkFrame>(Message::Frame).empty()) << index;
        EXPECT_EQ(none.index(), index);
    }
    // Neither reached the one peer there is.
    std::this_thread::sleep_for(250ms);
    EXPECT_TRUE(pair.b->arrived<LinkFrame>(Message::Frame).empty());
}

TEST(NetLink, ArrivedDrainsSoASecondCallIsEmpty) {
    Pair pair = joinedPair("net link drains", theMap());

    ASSERT_EQ(pair.a->send(Message::Frame, LinkFrame{.role = 1, .protocolState = 0, .payload = 0, .sequence = 0}),
              net::Status::Ok);
    ASSERT_EQ(collect<LinkFrame>(*pair.b, Message::Frame, 1).size(), 1u);
    EXPECT_TRUE(pair.b->arrived<LinkFrame>(Message::Frame).empty());

    const LinkFrame second{.role = 2, .protocolState = 0, .payload = 0, .sequence = 1};
    ASSERT_EQ(pair.a->send(Message::Frame, second), net::Status::Ok);
    const std::vector<net::Arrived<LinkFrame>> later = collect<LinkFrame>(*pair.b, Message::Frame, 1);
    ASSERT_EQ(later.size(), 1u);
    EXPECT_EQ(later[0].value, second);
}

TEST(NetLink, APeerIndexIsStableAsPeersComeAndGo) {
    Room room = openRoom(2);

    room.clients[0].reset();
    ASSERT_TRUE(waitUntil([&] { return !room.server->peer(0).connected(); }));
    EXPECT_TRUE(room.server->peer(1).connected());

    net::Link third;
    third.messages(theMap());
    ASSERT_EQ(third.open(net::Tcp{.host = "127.0.0.1", .port = room.port}).status, net::Status::Ok);
    ASSERT_TRUE(waitUntil([&] { return room.server->peerCount() == 3; }));
    EXPECT_TRUE(room.server->peer(2).connected());
    EXPECT_FALSE(room.server->peer(0).connected());

    ASSERT_EQ(third.send(Message::Seat, Seat{.seat = 9}), net::Status::Ok);
    const std::vector<net::Arrived<Seat>> got = collect<Seat>(*room.server, Message::Seat, 1);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].peer, 2);
}

}  // namespace

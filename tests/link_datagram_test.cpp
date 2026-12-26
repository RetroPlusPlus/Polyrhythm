// A link's datagram peers, as a game reaches them through <retropp/messages.h>: a peer at an address the
// game opens, a port that takes peers as they speak, the ring that keeps a datagram peer's newest messages,
// and a stream peer and a datagram peer in one map.
//
// Every socket binds 127.0.0.1 port 0 and reads back the port the OS chose, so jobs running side by side
// never meet on a fixed number. A link carries its messages on a thread of its own, so every read here waits
// for what it expects, bounded by kLiveness; nothing here asserts how fast a datagram crosses.

#include "retropp/messages.h"

// The public header brings no OS socket header with it.
#if defined(AF_INET) || defined(SOCK_STREAM) || defined(_WINSOCK2API_)
#error "retropp/messages.h pulled an OS socket header into this translation unit"
#endif

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <span>
#include <thread>
#include <vector>

namespace {

using namespace std::chrono_literals;

namespace net = retropp::net;

constexpr auto kSettle   = 5000ms;
constexpr auto kLiveness = 60000ms;

// The test's own vocabulary, the same one link_test.cpp declares.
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

net::MessageMap theMap() {
    return net::MessageMap{
        {Message::Frame,
         net::wire(&LinkFrame::role, &LinkFrame::protocolState, &LinkFrame::payload, &LinkFrame::sequence)},
        {Message::Ready, net::wire(&Ready::code)},
        {Message::Seat, net::wire(&Seat::seat)},
        {Message::Roster, net::wire(&Roster::seats)},
    };
}

// A Frame as its bytes cross the wire: id 0, a length of 5, then the fields in the order theMap names them.
std::array<std::byte, 8> frameBytes(std::uint8_t role, std::uint16_t sequence) {
    return {std::byte{0x00},
            std::byte{0x05},
            std::byte{0x00},
            static_cast<std::byte>(role),
            std::byte{0x02},
            std::byte{0x7A},
            static_cast<std::byte>(sequence & 0xFF),
            static_cast<std::byte>(sequence >> 8)};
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

TEST(NetLinkDatagram, ADatagramPeerCarriesAMessageEachWay) {
    net::Link server;
    net::Link client;
    server.messages(theMap());
    client.messages(theMap());

    const net::Taken taken = server.bind({.host = "127.0.0.1", .port = 0});
    ASSERT_EQ(taken.status, net::Status::Ok);
    ASSERT_NE(taken.port, 0);

    const net::Joined joined = client.open(net::Udp{.host = "127.0.0.1", .port = taken.port});
    ASSERT_EQ(joined.status, net::Status::Ok);
    EXPECT_EQ(joined.peer, 0);
    EXPECT_TRUE(client.peer(0).connected());
    EXPECT_EQ(client.peer(0).address().host, "127.0.0.1");
    EXPECT_EQ(client.peer(0).address().port, taken.port);

    const LinkFrame sent{.role = 0x29, .protocolState = 0x02, .payload = 0x7A, .sequence = 0x1234};
    ASSERT_EQ(client.send(Message::Frame, sent), net::Status::Ok);
    ASSERT_TRUE(waitUntil([&] { return server.peerCount() == 1; }));
    const std::vector<net::Arrived<LinkFrame>> got = collect<LinkFrame>(server, Message::Frame, 1);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].value, sent);
    EXPECT_EQ(got[0].peer, 0);
    EXPECT_EQ(server.peer(0).address().host, "127.0.0.1");
    EXPECT_NE(server.peer(0).address().port, 0);

    ASSERT_EQ(server.send(Message::Ready, Ready{.code = 7}), net::Status::Ok);
    const std::vector<net::Arrived<Ready>> back = collect<Ready>(client, Message::Ready, 1);
    ASSERT_EQ(back.size(), 1u);
    EXPECT_EQ(back[0].value.code, 7);
    EXPECT_EQ(back[0].peer, 0);
}

TEST(NetLinkDatagram, ADatagramFromAStrangerOnADialingSocketIsDropped) {
    net::Bound remote   = net::bindDatagram({.host = "127.0.0.1", .port = 0});
    net::Bound stranger = net::bindDatagram({.host = "127.0.0.1", .port = 0});
    ASSERT_EQ(remote.status, net::Status::Ok);
    ASSERT_EQ(stranger.status, net::Status::Ok);

    net::Link client;
    client.messages(theMap());
    ASSERT_EQ(client.open(net::Udp{.host = "127.0.0.1", .port = remote.socket.port()}).status, net::Status::Ok);
    ASSERT_EQ(client.send(Message::Frame, LinkFrame{.role = 1, .protocolState = 0, .payload = 0, .sequence = 0}),
              net::Status::Ok);

    // The client's dialing socket, as the sender of what reached the remote socket.
    ASSERT_EQ(remote.socket.waitReadable(kLiveness), net::Status::Ok);
    std::array<std::byte, 64> buffer{};
    const net::Received       heard = remote.socket.receive(buffer);
    ASSERT_EQ(heard.status, net::Status::Ok);
    ASSERT_EQ(heard.bytes, 8u);
    const net::Endpoint dialing{.host = "127.0.0.1", .port = heard.from.port};

    // The stranger shares the remote socket's host and not its port.
    ASSERT_EQ(stranger.socket.send(dialing, frameBytes(0x55, 0x5555)).status, net::Status::Ok);
    std::this_thread::sleep_for(250ms);
    EXPECT_EQ(client.peerCount(), 1);
    EXPECT_TRUE(client.arrived<LinkFrame>(Message::Frame).empty());

    ASSERT_EQ(remote.socket.send(dialing, frameBytes(0x66, 0x0102)).status, net::Status::Ok);
    const std::vector<net::Arrived<LinkFrame>> got = collect<LinkFrame>(client, Message::Frame, 1, kSettle);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].peer, 0);
    EXPECT_EQ(got[0].value.role, 0x66);
    EXPECT_EQ(got[0].value.sequence, 0x0102);
    EXPECT_EQ(client.peerCount(), 1);
}

TEST(NetLinkDatagram, TheRingKeepsTheNewestAndTheOldestFallOff) {
    net::Link server;
    net::Link client;
    server.messages(theMap());
    client.messages(theMap());

    const net::Taken taken = server.bind({.host = "127.0.0.1", .port = 0});
    ASSERT_EQ(taken.status, net::Status::Ok);
    ASSERT_EQ(client.open(net::Udp{.host = "127.0.0.1", .port = taken.port}).status, net::Status::Ok);

    // A socket whose receive buffer is full drops what arrives next, and 300 datagrams fill a small one. Each
    // batch ends with a Ready the server reads before the next batch goes, so the buffer holds one batch at most.
    // The frames stay unread, and the ring fills with them.
    constexpr int kSent  = 300;
    constexpr int kBatch = 50;
    for (int i = 0; i < kSent; ++i) {
        const LinkFrame frame{.role = 1, .protocolState = 0, .payload = 0, .sequence = static_cast<std::uint16_t>(i)};
        ASSERT_EQ(client.send(Message::Frame, frame), net::Status::Ok) << "frame " << i;
        if ((i + 1) % kBatch != 0) continue;
        ASSERT_EQ(client.send(Message::Ready, Ready{.code = 1}), net::Status::Ok);
        ASSERT_EQ(collect<Ready>(server, Message::Ready, 1).size(), 1u) << "after frame " << i;
    }

    // A loopback that drops a datagram lowers the count and raises the first; a ring that kept the oldest
    // would answer a first of 0, and one that dropped the newest a last below 299.
    const std::span<const net::Arrived<LinkFrame>> frames = server.arrived<LinkFrame>(Message::Frame);
    ASSERT_FALSE(frames.empty());
    EXPECT_LE(frames.size(), static_cast<std::size_t>(net::kDatagramRing - 1));
    for (std::size_t i = 1; i < frames.size(); ++i) {
        EXPECT_LT(frames[i - 1].value.sequence, frames[i].value.sequence) << "at " << i;
    }
    EXPECT_EQ(frames.back().value.sequence, kSent - 1);
    EXPECT_GE(frames.front().value.sequence, kSent - (net::kDatagramRing - 1));
}

TEST(NetLinkDatagram, AStreamPeerAndADatagramPeerShareOneMap) {
    net::Link server;
    server.messages(theMap());
    const net::Taken listening = server.listen({.host = "127.0.0.1", .port = 0});
    const net::Taken bound     = server.bind({.host = "127.0.0.1", .port = 0});
    ASSERT_EQ(listening.status, net::Status::Ok);
    ASSERT_EQ(bound.status, net::Status::Ok);

    net::Link streamed;
    net::Link datagrams;
    streamed.messages(theMap());
    datagrams.messages(theMap());
    ASSERT_EQ(streamed.open(net::Tcp{.host = "127.0.0.1", .port = listening.port}).status, net::Status::Ok);
    ASSERT_EQ(datagrams.open(net::Udp{.host = "127.0.0.1", .port = bound.port}).status, net::Status::Ok);

    ASSERT_EQ(streamed.send(Message::Seat, Seat{.seat = 1}), net::Status::Ok);
    ASSERT_EQ(datagrams.send(Message::Seat, Seat{.seat = 2}), net::Status::Ok);
    const std::vector<net::Arrived<Seat>> seats = collect<Seat>(server, Message::Seat, 2);
    ASSERT_EQ(seats.size(), 2u);
    EXPECT_NE(seats[0].peer, seats[1].peer);
    const std::set<int> got{seats[0].value.seat, seats[1].value.seat};
    EXPECT_EQ(got, (std::set<int>{1, 2}));

    const Roster roster{.seats = {0x10, 0x21, 0x32, 0x43}};
    ASSERT_EQ(server.send(Message::Roster, roster), net::Status::Ok);
    const std::vector<net::Arrived<Roster>> overStream   = collect<Roster>(streamed, Message::Roster, 1);
    const std::vector<net::Arrived<Roster>> overDatagram = collect<Roster>(datagrams, Message::Roster, 1);
    ASSERT_EQ(overStream.size(), 1u);
    ASSERT_EQ(overDatagram.size(), 1u);
    EXPECT_EQ(overStream[0].value.seats, roster.seats);
    EXPECT_EQ(overDatagram[0].value.seats, roster.seats);
}

TEST(NetLinkDatagram, ADialedDatagramPeerIsConnectedFromItsFirstRead) {
    net::Bound remote = net::bindDatagram({.host = "127.0.0.1", .port = 0});
    ASSERT_EQ(remote.status, net::Status::Ok);

    net::Link client;
    client.messages(theMap());
    ASSERT_EQ(client.open(net::Udp{.host = "127.0.0.1", .port = remote.socket.port()}).status, net::Status::Ok);
    EXPECT_TRUE(client.peer(0).connected());
    EXPECT_EQ(client.peer(0).status(), net::Status::Ok);

    const net::Status answered = client.peer(0).send(Message::Ready, Ready{.code = 3});
    EXPECT_EQ(answered, net::Status::Ok);
    EXPECT_EQ(client.peer(0).status(), answered);
}

}  // namespace

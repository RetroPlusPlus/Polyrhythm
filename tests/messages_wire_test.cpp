// A message's wire format and the frame it crosses as: a header of the message's id and its fields'
// length, least significant byte first, then each declared field's bytes as they lie in memory, in the
// order the declaration names them, with no padding. Every expected byte below follows from that rule
// alone, worked out by hand. The message map is a value: rows in the order declared, one per message.

#include "retropp/messages.h"

#include "src/net/frame.h"

#include <gtest/gtest.h>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <vector>

namespace {

namespace net = retropp::net;

enum class Message : std::uint8_t { Frame, Ready, Bye };

struct LinkFrame {
    std::uint8_t  role;
    std::uint8_t  protocolState;
    std::uint8_t  payload;
    std::uint16_t sequence;
};
struct Ready {
    std::uint8_t code;
};
struct Bye {};
struct Other {
    std::uint32_t x;
};

struct Padded {
    std::uint8_t  a;
    std::uint32_t b;
};

struct Three {
    std::uint8_t first  = 0x11;
    std::uint8_t second = 0x22;
    std::uint8_t third  = 0x33;
};

struct Triple {
    std::array<std::uint16_t, 3> values;
};

enum class Kind : std::uint16_t { A = 0x0A0B };

struct Measures {
    float  f;
    double d;
    Kind   kind;
};

struct Inner {
    std::uint8_t a;
};
struct HasVector {
    std::vector<int> values;
};

std::vector<std::byte> bytes(std::initializer_list<int> values) {
    std::vector<std::byte> out;
    for (int v : values) out.push_back(static_cast<std::byte>(v));
    return out;
}

template <typename T>
std::vector<std::byte> encode(net::MessageId id, const net::WireFormat& format, const T& value) {
    std::vector<std::byte> frame(net::kFrameHeaderBytes + format.size());
    EXPECT_EQ(net::encodeFrame(id, format, &value, frame), frame.size());
    return frame;
}

auto frameWire() {
    return net::wire(&LinkFrame::role, &LinkFrame::protocolState, &LinkFrame::payload, &LinkFrame::sequence);
}

net::MessageMap threeRows() {
    net::MessageMap map{
        {Message::Frame,
         net::wire(&LinkFrame::role, &LinkFrame::protocolState, &LinkFrame::payload, &LinkFrame::sequence)},
        {Message::Ready, net::wire(&Ready::code)},
        {Message::Bye, net::wire<Bye>()},
    };
    return map;
}

TEST(NetMessages, AFrameIsItsIdItsLengthAndItsFieldsInDeclarationOrder) {
    const net::MessageMap map = threeRows();
    const net::MessageRow* row = map.row(net::messageId(Message::Frame));
    ASSERT_NE(row, nullptr);

    const LinkFrame frame{.role = 0x29, .protocolState = 0x02, .payload = 0x7A, .sequence = 0x1234};
    EXPECT_EQ(encode(row->message, row->format, frame), bytes({0x00, 0x05, 0x00, 0x29, 0x02, 0x7A, 0x34, 0x12}));
}

TEST(NetMessages, PaddingNeverCrosses) {
    static_assert(sizeof(Padded) == 8);
    const auto padded = net::wire(&Padded::a, &Padded::b);
    static_assert(decltype(padded)::kSize == 5);
    EXPECT_EQ(padded.format.size(), 5u);

    const Padded value{.a = 0x11, .b = 0x44332211};
    EXPECT_EQ(encode(1, padded.format, value), bytes({0x01, 0x05, 0x00, 0x11, 0x11, 0x22, 0x33, 0x44}));
}

TEST(NetMessages, FieldsCopyInTheOrderDeclaredNotTheOrderTheyLieInMemory) {
    const auto three = net::wire(&Three::third, &Three::first, &Three::second);

    const std::vector<std::byte> frame = encode(0, three.format, Three{});
    EXPECT_EQ(std::vector<std::byte>(frame.begin() + net::kFrameHeaderBytes, frame.end()), bytes({0x33, 0x11, 0x22}));

    Three decoded{.first = 0, .second = 0, .third = 0};
    ASSERT_TRUE(net::decodeFrame(three.format, bytes({0x00, 0x03, 0x00, 0x33, 0x11, 0x22}), &decoded));
    EXPECT_EQ(decoded.first, 0x11);
    EXPECT_EQ(decoded.second, 0x22);
    EXPECT_EQ(decoded.third, 0x33);
}

TEST(NetMessages, AnArrayFieldCopiesEveryElement) {
    const auto triple = net::wire(&Triple::values);
    static_assert(decltype(triple)::kSize == 6);
    EXPECT_EQ(triple.format.size(), 6u);

    const Triple value{.values = {0x0102, 0x0304, 0x0506}};
    const std::vector<std::byte> frame = encode(0, triple.format, value);
    EXPECT_EQ(std::vector<std::byte>(frame.begin() + net::kFrameHeaderBytes, frame.end()),
              bytes({0x02, 0x01, 0x04, 0x03, 0x06, 0x05}));
}

TEST(NetMessages, AMessageWithNoFieldsIsAHeaderAlone) {
    const auto bye = net::wire<Bye>();
    static_assert(decltype(bye)::kSize == 0);
    EXPECT_EQ(bye.format.size(), 0u);
    EXPECT_EQ(encode(2, bye.format, Bye{}), bytes({0x02, 0x00, 0x00}));
}

TEST(NetMessages, DecodingReadsBackWhatEncodingWrote) {
    const auto              frameFormat = frameWire();
    const LinkFrame         sent{.role = 0x29, .protocolState = 0x02, .payload = 0x7A, .sequence = 0x1234};
    const std::vector<std::byte> frame = encode(0, frameFormat.format, sent);

    LinkFrame received{.role = 0, .protocolState = 0, .payload = 0, .sequence = 0};
    ASSERT_TRUE(net::decodeFrame(frameFormat.format, frame, &received));
    EXPECT_EQ(received.role, sent.role);
    EXPECT_EQ(received.protocolState, sent.protocolState);
    EXPECT_EQ(received.payload, sent.payload);
    EXPECT_EQ(received.sequence, sent.sequence);

    const auto     measuresFormat = net::wire(&Measures::f, &Measures::d, &Measures::kind);
    const Measures measures{.f = 1.5f, .d = -2.25, .kind = Kind::A};
    Measures       back{.f = 0.0f, .d = 0.0, .kind = Kind{}};
    ASSERT_TRUE(net::decodeFrame(measuresFormat.format, encode(0, measuresFormat.format, measures), &back));
    EXPECT_EQ(std::bit_cast<std::uint32_t>(back.f), std::bit_cast<std::uint32_t>(1.5f));
    EXPECT_EQ(std::bit_cast<std::uint64_t>(back.d), std::bit_cast<std::uint64_t>(-2.25));
    EXPECT_EQ(back.kind, Kind::A);

    // The header says four bytes of fields; the row declares five.
    std::vector<std::byte> disagreeing = frame;
    disagreeing[1]                     = std::byte{0x04};
    LinkFrame untouched{.role = 0, .protocolState = 0, .payload = 0, .sequence = 0};
    EXPECT_FALSE(net::decodeFrame(frameFormat.format, disagreeing, &untouched));
    EXPECT_EQ(untouched.sequence, 0);
}

TEST(NetMessages, TheMapIsAValue) {
    net::MessageMap map = threeRows();
    ASSERT_EQ(map.rows().size(), 3u);
    EXPECT_EQ(map.rows()[0].message, net::messageId(Message::Frame));
    EXPECT_EQ(map.rows()[1].message, net::messageId(Message::Ready));
    EXPECT_EQ(map.rows()[2].message, net::messageId(Message::Bye));

    map.declare(Message::Ready, net::wire(&Other::x));
    ASSERT_EQ(map.rows().size(), 3u);
    EXPECT_EQ(map.rows()[1].message, net::messageId(Message::Ready));
    EXPECT_EQ(map.rows()[1].format.size(), sizeof(Other::x));

    const net::MessageMap before = map;
    map.undeclare(Message::Bye);
    EXPECT_EQ(map.rows().size(), 2u);
    EXPECT_EQ(before.rows().size(), 3u);
}

// The map is declared out of the enum's order: Bye, Frame and Ready are ids 2, 0 and 1 at positions 0, 1 and 2,
// with widths 0, 5 and 1, so no message's id is its row's position or its width. Id 5 is Frame's width and no
// message's id.
TEST(NetMessages, ARowIsFoundByItsId) {
    const net::MessageMap map{
        {Message::Bye, net::wire<Bye>()},
        {Message::Frame,
         net::wire(&LinkFrame::role, &LinkFrame::protocolState, &LinkFrame::payload, &LinkFrame::sequence)},
        {Message::Ready, net::wire(&Ready::code)},
    };

    const net::MessageRow* frame = map.row(net::messageId(Message::Frame));
    ASSERT_NE(frame, nullptr);
    EXPECT_EQ(frame->format.size(), 5u);

    const net::MessageRow* ready = map.row(net::messageId(Message::Ready));
    ASSERT_NE(ready, nullptr);
    EXPECT_EQ(ready->format.size(), 1u);

    const net::MessageRow* bye = map.row(net::messageId(Message::Bye));
    ASSERT_NE(bye, nullptr);
    EXPECT_EQ(bye->format.size(), 0u);

    EXPECT_EQ(map.row(5), nullptr);
    EXPECT_EQ(map.row(200), nullptr);

    const net::MessageMap empty;
    for (int id = 0; id < net::kMaxMessages; ++id) {
        EXPECT_EQ(empty.row(static_cast<net::MessageId>(id)), nullptr) << "id " << id;
    }
}

TEST(NetMessages, AWireSizeIsKnownAtCompileTime) {
    static_assert(decltype(frameWire())::kSize == 5);
    static_assert(decltype(net::wire(&Triple::values))::kSize == 6);
    static_assert(decltype(net::wire<Bye>())::kSize == 0);
    static_assert(net::kFrameHeaderBytes == 3);
    SUCCEED();
}

TEST(NetMessages, WhatIsNotAWireFieldOrAWireStructIsRefused) {
    static_assert(!net::WireField<Inner>);
    static_assert(!net::WireField<int*>);
    static_assert(net::WireField<std::array<std::uint8_t, 256>>);
    static_assert(net::WireField<std::array<std::array<std::uint8_t, 4>, 4>>);
    static_assert(!net::WireStruct<HasVector>);
    static_assert(net::WireStruct<LinkFrame>);
    SUCCEED();
}

}  // namespace

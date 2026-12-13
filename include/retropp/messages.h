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

}  // namespace retropp::net

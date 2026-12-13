#pragma once

// The frame a message crosses the wire as: a three-byte header — the message's id, then the length of its
// fields as two bytes, least significant first — and then the fields, each copied from where it lies in
// the struct, in the order its wire format names them.
//
// The length is what lets a receiver step over a message it has no row for, or one whose row is a
// different size, and land on the next frame's header. This header names no OS type.

#include "retropp/messages.h"

#include <cstddef>
#include <span>

namespace retropp::net {

// What a frame's header says: whose message it is, and how many bytes of fields follow.
struct FrameHeader {
    MessageId   message = 0;
    std::size_t length  = 0;
};

// Read the header at the front of `bytes`, which holds at least kFrameHeaderBytes.
[[nodiscard]] FrameHeader readFrameHeader(std::span<const std::byte> bytes) noexcept;

// Write `value` as message `message` under `format` into `into`: the header, then the fields. Answers the
// frame's size, kFrameHeaderBytes + format.size(), or 0 with nothing written when `into` is shorter.
// `value` points at the struct the format was declared on.
[[nodiscard]] std::size_t encodeFrame(MessageId message, const WireFormat& format, const void* value,
                                      std::span<std::byte> into) noexcept;

// Copy the fields of `frame` — one whole frame, header included — into `value` under `format`. Answers
// false, leaving `value` as it was, when the header's length is not format.size() or `frame` is not
// exactly the header and that many bytes.
[[nodiscard]] bool decodeFrame(const WireFormat& format, std::span<const std::byte> frame, void* value) noexcept;

}  // namespace retropp::net

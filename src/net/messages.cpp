#include "retropp/messages.h"

#include "src/net/frame.h"

#include <cstring>
#include <utility>
#include <vector>

namespace retropp::net {

namespace {

// The struct a row made from a bare format is typed by. The row's format carries its own tag, so this
// type names nothing a game sees.
struct Untyped {};

}  // namespace

MessageMap::MessageMap(std::initializer_list<MessageRow> rows) {
    for (const MessageRow& row : rows) declareId(row.message, row.format);
}

const MessageRow* MessageMap::row(MessageId id) const noexcept {
    for (const MessageRow& row : rows_) {
        if (row.message == id) return &row;
    }
    return nullptr;
}

void MessageMap::declareId(MessageId id, WireFormat format) {
    for (MessageRow& row : rows_) {
        if (row.message == id) {
            row.format = std::move(format);
            return;
        }
    }
    rows_.emplace_back(id, Wire<Untyped>{.format = std::move(format)});
}

void MessageMap::undeclareId(MessageId id) {
    std::erase_if(rows_, [id](const MessageRow& row) { return row.message == id; });
}

FrameHeader readFrameHeader(std::span<const std::byte> bytes) noexcept {
    return FrameHeader{
        .message = static_cast<MessageId>(bytes[0]),
        .length  = static_cast<std::size_t>(bytes[1]) | (static_cast<std::size_t>(bytes[2]) << 8),
    };
}

std::size_t encodeFrame(MessageId message, const WireFormat& format, const void* value,
                        std::span<std::byte> into) noexcept {
    const std::size_t length = format.size();
    if (into.size() < kFrameHeaderBytes + length) return 0;
    into[0] = static_cast<std::byte>(message);
    into[1] = static_cast<std::byte>(length & 0xFF);
    into[2] = static_cast<std::byte>(length >> 8);
    const auto* from = static_cast<const std::byte*>(value);
    std::size_t at   = kFrameHeaderBytes;
    for (const WireFieldSpec& field : format.fields()) {
        std::memcpy(into.data() + at, from + field.offset, field.width);
        at += field.width;
    }
    return at;
}

bool decodeFrame(const WireFormat& format, std::span<const std::byte> frame, void* value) noexcept {
    if (frame.size() < kFrameHeaderBytes) return false;
    const FrameHeader header = readFrameHeader(frame);
    if (header.length != format.size() || frame.size() != kFrameHeaderBytes + header.length) return false;
    auto*       to = static_cast<std::byte*>(value);
    std::size_t at = kFrameHeaderBytes;
    for (const WireFieldSpec& field : format.fields()) {
        std::memcpy(to + field.offset, frame.data() + at, field.width);
        at += field.width;
    }
    return true;
}

}  // namespace retropp::net

// The TLS seam on Android. Every call answers Status::Other: a stream secured here does not come up, and
// nothing is linked for it.

#include "src/net/tls.h"

#include <utility>

namespace retropp::net {

struct TlsStream::State {};

TlsStream::TlsStream()  = default;
TlsStream::~TlsStream() = default;
TlsStream::TlsStream(TlsStream&& other) noexcept : state_(std::move(other.state_)) {}
TlsStream& TlsStream::operator=(TlsStream&& other) noexcept {
    state_ = std::move(other.state_);
    return *this;
}

Secured tlsClient(std::unique_ptr<Stream>, const TlsClientConfig&) { return Secured{.status = Status::Other}; }
Secured tlsServer(std::unique_ptr<Stream>, const TlsServerConfig&) { return Secured{.status = Status::Other}; }

Status   TlsStream::handshake(std::chrono::milliseconds) { return Status::Other; }
bool     TlsStream::settled() const noexcept { return false; }
Transfer TlsStream::send(std::span<const std::byte>) { return Transfer{.status = Status::Other}; }
Transfer TlsStream::receive(std::span<std::byte>) { return Transfer{.status = Status::Other}; }
Status   TlsStream::waitReadable(std::chrono::milliseconds) { return Status::Other; }
bool     TlsStream::closed() const noexcept { return true; }

Status certificateExpiry(std::span<const std::byte>, std::int64_t&) { return Status::Other; }

}  // namespace retropp::net

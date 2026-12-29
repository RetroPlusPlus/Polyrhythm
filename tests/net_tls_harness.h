#pragma once

// The TLS cases' harness: the committed fixtures, the in-process pair, the two ends brought up with the loopback
// certificate pinned, and the driver that carries two ends living in one thread through their handshake. Shared
// by every file that brings up both ends of a TLS stream.

#include "src/net/in_process.h"
#include "src/net/tls.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace net_tls_harness {

using namespace std::chrono_literals;

using retropp::net::Certificate;
using retropp::net::InProcessStream;
using retropp::net::openInProcessStream;
using retropp::net::Status;
using retropp::net::Stream;
using retropp::net::TlsClientConfig;
using retropp::net::tlsClient;
using retropp::net::TlsServerConfig;
using retropp::net::tlsServer;
using retropp::net::TlsStream;

constexpr auto kPassword = "retropp-test";

// How long the handshake driver keeps going before calling it stuck. Deliberately far longer than any
// handshake takes — nothing here asserts how FAST a handshake is, and this bound exists only so a stall
// ends the case instead of the run. Set wide because the alternative is a bound that encodes how loaded
// the machine was: a handshake that settles in a fifth of a second locally has been seen to miss five
// seconds once inside a larger batch, and a liveness guard tripping on machine load is a flake, not a
// finding.
constexpr auto kLiveness = 60000ms;

inline std::vector<std::byte> readFixture(const std::string& name) {
    const std::string path = std::string(RETROPP_FIXTURES_DIR) + "/tls/" + name;
    std::ifstream     file(path, std::ios::binary);
    if (!file) return {};

    // Named rather than written inline: as a temporary the second iterator parses as a function type.
    std::istreambuf_iterator<char> begin(file);
    std::istreambuf_iterator<char> end;
    const std::vector<char>        raw(begin, end);

    std::vector<std::byte> bytes(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        bytes[i] = static_cast<std::byte>(static_cast<unsigned char>(raw[i]));
    }
    return bytes;
}

// Two ends of a named in-process pair — the same contract with no OS beneath it.
inline testing::AssertionResult inProcessPair(const char* name, std::unique_ptr<Stream>& first,
                                       std::unique_ptr<Stream>& second) {
    auto one = std::make_unique<InProcessStream>();
    auto two = std::make_unique<InProcessStream>();
    if (openInProcessStream(name, *one) != Status::Ok ||
        openInProcessStream(name, *two) != Status::Ok) {
        return testing::AssertionFailure() << "could not open both ends of '" << name << "'";
    }
    first  = std::move(one);
    second = std::move(two);
    return testing::AssertionSuccess();
}

// Carries both ends to a conclusion. Two ends living in one thread each need the other's bytes, so
// neither may wait: they alternate with a zero timeout, making what progress they can.
//
// Answers Ok once both have settled, Untrusted the moment the client reaches that verdict, and TimedOut
// if neither happens in time.
inline Status driveHandshake(TlsStream& client, TlsStream& server) {
    const auto deadline = std::chrono::steady_clock::now() + kLiveness;
    while (std::chrono::steady_clock::now() < deadline) {
        if (!client.settled()) {
            const Status step = client.handshake(0ms);
            if (step != Status::Ok && step != Status::WouldBlock) return step;
        }
        if (!server.settled()) {
            const Status step = server.handshake(0ms);
            if (step != Status::Ok && step != Status::WouldBlock) return step;
        }
        if (client.settled() && server.settled()) return Status::Ok;
    }
    return Status::TimedOut;
}

// A client that accepts exactly the loopback certificate and nothing else, and a server presenting the
// identity named.
struct Ends {
    TlsStream client;
    TlsStream server;
};

inline testing::AssertionResult bringUp(std::unique_ptr<Stream> clientCarrier,
                                 std::unique_ptr<Stream> serverCarrier, const char* serverIdentity,
                                 Ends& ends) {
    const std::vector<std::byte> identity = readFixture(serverIdentity);
    const std::vector<std::byte> pinned   = readFixture("loopback-cert.der");
    if (identity.empty() || pinned.empty()) {
        return testing::AssertionFailure() << "a TLS fixture is missing or empty";
    }

    const TlsClientConfig accepting{.hostname = "localhost",
                                    .pinned   = std::vector<Certificate>{pinned}};
    const TlsServerConfig presenting{.identity = identity, .password = kPassword};

    retropp::net::Secured client = tlsClient(std::move(clientCarrier), accepting);
    if (client.status != Status::Ok) {
        return testing::AssertionFailure() << "could not take the client side";
    }
    retropp::net::Secured server = tlsServer(std::move(serverCarrier), presenting);
    if (server.status != Status::Ok) {
        return testing::AssertionFailure() << "could not take the server side";
    }
    ends.client = std::move(*client.stream);
    ends.server = std::move(*server.stream);
    return testing::AssertionSuccess();
}

}  // namespace net_tls_harness

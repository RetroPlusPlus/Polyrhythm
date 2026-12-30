// A certificate's notAfter time read from its own DER (src/net/der_validity.h): the committed loopback fixture's
// expiry; the two forms RFC 5280 gives a time, GeneralizedTime and UTCTime, with UTCTime's two-digit year read in
// the century the RFC assigns it; lengths in the long form; and a certificate cut short. Every certificate but the
// fixture is built here, element by element, with a notBefore of 2026-01-01.

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string_view>
#include <vector>

#include "net_tls_harness.h"
#include "src/net/der_validity.h"

namespace retropp::net {
namespace {

using Bytes = std::vector<std::byte>;

constexpr std::uint8_t kSequence         = 0x30;
constexpr std::uint8_t kInteger          = 0x02;
constexpr std::uint8_t kObjectIdentifier = 0x06;
constexpr std::uint8_t kBitString        = 0x03;
constexpr std::uint8_t kVersion          = 0xA0;
constexpr std::uint8_t kUtcTime          = 0x17;
constexpr std::uint8_t kGeneralizedTime  = 0x18;

// One element: the tag, the length — the short form below 128, the long form from 128 — and the contents.
Bytes element(std::uint8_t tag, const Bytes& contents) {
    Bytes out{std::byte{tag}};
    if (contents.size() < 0x80) {
        out.push_back(static_cast<std::byte>(contents.size()));
    } else {
        Bytes length;
        for (std::size_t rest = contents.size(); rest != 0; rest >>= 8) {
            length.insert(length.begin(), static_cast<std::byte>(rest & 0xFF));
        }
        out.push_back(static_cast<std::byte>(0x80 | length.size()));
        out.insert(out.end(), length.begin(), length.end());
    }
    out.insert(out.end(), contents.begin(), contents.end());
    return out;
}

Bytes ascii(std::string_view text) {
    Bytes out;
    for (const char c : text) out.push_back(static_cast<std::byte>(c));
    return out;
}

Bytes joined(std::initializer_list<Bytes> parts) {
    Bytes out;
    for (const Bytes& part : parts) out.insert(out.end(), part.begin(), part.end());
    return out;
}

// A certificate valid from 2026-01-01 to `notAfter`, written in the form `timeTag` names, whose issuer's contents
// are `issuerBytes` bytes long.
Bytes certificate(std::uint8_t timeTag, std::string_view notAfter, std::size_t issuerBytes = 8) {
    const Bytes algorithm = element(kSequence, element(kObjectIdentifier, {std::byte{0x2A}}));
    const Bytes validity  = element(kSequence, joined({element(kUtcTime, ascii("260101000000Z")),
                                                       element(timeTag, ascii(notAfter))}));
    const Bytes tbs       = element(kSequence, joined({element(kVersion, element(kInteger, {std::byte{2}})),
                                                       element(kInteger, {std::byte{0x01}}),
                                                       algorithm,
                                                       element(kSequence, Bytes(issuerBytes, std::byte{0x41})),
                                                       validity,
                                                       element(kSequence, {}),
                                                       element(kSequence, {})}));
    return element(kSequence, joined({tbs, algorithm, element(kBitString, {std::byte{0}})}));
}

TEST(DerValidity, TheFixtureCertificateExpiresInSeptember2046) {
    const Bytes fixture = net_tls_harness::readFixture("loopback-cert.der");
    ASSERT_FALSE(fixture.empty());
    EXPECT_EQ(detail::certificateNotAfter(fixture), std::optional<std::int64_t>{2420244795});  // 2046-09-11 02:13:15
}

TEST(DerValidity, AGeneralizedTimeIsRead) {
    EXPECT_EQ(detail::certificateNotAfter(certificate(kGeneralizedTime, "20500101000000Z")),
              std::optional<std::int64_t>{2524608000});  // 2050-01-01
}

TEST(DerValidity, AUtcTimeYearBelowFiftyIsThisCentury) {
    EXPECT_EQ(detail::certificateNotAfter(certificate(kUtcTime, "490101000000Z")),
              std::optional<std::int64_t>{2493072000});  // 2049-01-01
}

TEST(DerValidity, AUtcTimeYearFromFiftyIsLastCentury) {
    EXPECT_EQ(detail::certificateNotAfter(certificate(kUtcTime, "500101000000Z")),
              std::optional<std::int64_t>{-631152000});  // 1950-01-01
}

TEST(DerValidity, ALongFormLengthIsWalked) {
    const Bytes longIssuer = certificate(kUtcTime, "300101000000Z", 200);
    ASSERT_NE(std::to_integer<int>(longIssuer[1]) & 0x80, 0) << "the certificate's own length takes the long form";
    EXPECT_EQ(detail::certificateNotAfter(longIssuer), std::optional<std::int64_t>{1893456000});  // 2030-01-01
}

TEST(DerValidity, ATruncatedCertificateReadsNothing) {
    const Bytes fixture = net_tls_harness::readFixture("loopback-cert.der");
    ASSERT_FALSE(fixture.empty());
    const Bytes notAfter = ascii("460911021315Z");
    const auto  at       = std::search(fixture.begin(), fixture.end(), notAfter.begin(), notAfter.end());
    ASSERT_NE(at, fixture.end()) << "the fixture's notAfter time";
    const Bytes cut(fixture.begin(), at + 6);  // inside the notAfter time
    EXPECT_EQ(detail::certificateNotAfter(cut), std::nullopt);
}

}  // namespace
}  // namespace retropp::net

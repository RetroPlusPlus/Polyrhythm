#pragma once

// A certificate's expiry read from its own DER encoding: the notAfter time of an X.509 certificate's validity field
// (RFC 5280 §4.1), as Unix seconds. The reader walks definite-length DER, takes the notAfter time in either of
// RFC 5280's forms, UTCTime or GeneralizedTime, in UTC, and answers nothing for any other encoding; it allocates
// nothing and throws nothing.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace retropp::net::detail {

namespace der {

// One element of a DER encoding: its tag, its contents, and the bytes after it in the enclosing span.
struct Element {
    std::uint8_t               tag = 0;
    std::span<const std::byte> contents;
    std::span<const std::byte> rest;
};

// The element at the front of `bytes`, with its length in the short or the long form; nothing when the tag takes
// more than one byte, the length is indefinite or wider than a size_t, or the header or contents run past the end.
[[nodiscard]] inline std::optional<Element> next(std::span<const std::byte> bytes) noexcept {
    if (bytes.size() < 2) return std::nullopt;
    const auto tag = std::to_integer<std::uint8_t>(bytes[0]);
    if ((tag & 0x1F) == 0x1F) return std::nullopt;
    const auto  first  = std::to_integer<std::uint8_t>(bytes[1]);
    std::size_t header = 2;
    std::size_t length = first;
    if ((first & 0x80) != 0) {
        const std::size_t count = first & 0x7F;
        if (count == 0 || count > sizeof(std::size_t) || bytes.size() - header < count) return std::nullopt;
        length = 0;
        for (std::size_t i = 0; i < count; ++i) {
            length = (length << 8) | std::to_integer<std::size_t>(bytes[header + i]);
        }
        header += count;
    }
    if (length > bytes.size() - header) return std::nullopt;
    return Element{.tag = tag, .contents = bytes.subspan(header, length), .rest = bytes.subspan(header + length)};
}

inline constexpr std::uint8_t kSequence        = 0x30;
inline constexpr std::uint8_t kInteger         = 0x02;
inline constexpr std::uint8_t kVersion         = 0xA0;  // the [0] EXPLICIT tag of TBSCertificate's version
inline constexpr std::uint8_t kUtcTime         = 0x17;
inline constexpr std::uint8_t kGeneralizedTime = 0x18;

// The decimal number `count` digits long at `at`, or -1 when one of them is not a digit.
[[nodiscard]] inline int digits(std::span<const std::byte> text, std::size_t at, std::size_t count) noexcept {
    int value = 0;
    for (std::size_t i = at; i < at + count; ++i) {
        const auto c = std::to_integer<unsigned char>(text[i]);
        if (c < '0' || c > '9') return -1;
        value = value * 10 + (c - '0');
    }
    return value;
}

// Days from 1970-01-01 to the given day of the proleptic Gregorian calendar.
[[nodiscard]] constexpr std::int64_t daysFromCivil(std::int64_t year, int month, int day) noexcept {
    year -= month <= 2 ? 1 : 0;
    const std::int64_t era       = (year >= 0 ? year : year - 399) / 400;
    const std::int64_t yearOfEra = year - era * 400;
    const std::int64_t dayOfYear = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
    const std::int64_t dayOfEra  = yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear;
    return era * 146097 + dayOfEra - 719468;
}

[[nodiscard]] constexpr int daysInMonth(int year, int month) noexcept {
    constexpr int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool    leap      = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return month == 2 && leap ? 29 : kDays[month - 1];
}

// A Time element as Unix seconds: UTCTime is YYMMDDHHMMSSZ, its years 50 to 99 in the 1900s and 00 to 49 in the
// 2000s (RFC 5280 §4.1.2.5.1); GeneralizedTime is YYYYMMDDHHMMSSZ (§4.1.2.5.2).
[[nodiscard]] inline std::optional<std::int64_t> unixSeconds(const Element& time) noexcept {
    std::size_t yearDigits = 0;
    if (time.tag == kUtcTime) {
        yearDigits = 2;
    } else if (time.tag == kGeneralizedTime) {
        yearDigits = 4;
    } else {
        return std::nullopt;
    }
    const std::span<const std::byte> text = time.contents;
    if (text.size() != yearDigits + 11 || std::to_integer<unsigned char>(text.back()) != 'Z') return std::nullopt;

    int year = digits(text, 0, yearDigits);
    if (year < 0) return std::nullopt;
    if (yearDigits == 2) year += year >= 50 ? 1900 : 2000;
    const int month  = digits(text, yearDigits, 2);
    const int day    = digits(text, yearDigits + 2, 2);
    const int hour   = digits(text, yearDigits + 4, 2);
    const int minute = digits(text, yearDigits + 6, 2);
    const int second = digits(text, yearDigits + 8, 2);
    if (month < 1 || month > 12 || day < 1 || day > daysInMonth(year, month) || hour < 0 || hour > 23 ||
        minute < 0 || minute > 59 || second < 0 || second > 59) {
        return std::nullopt;
    }
    return daysFromCivil(year, month, day) * 86400 + hour * 3600 + minute * 60 + second;
}

}  // namespace der

// The notAfter time of the certificate `certificate` encodes, as Unix seconds: the walk goes through the
// Certificate and its tbsCertificate, past the version when present, the serial number, the signature's
// algorithm and the issuer, into the validity, past its notBefore, to its notAfter. Nothing for a certificate
// that is malformed, cut short, or carries its time in another form.
[[nodiscard]] inline std::optional<std::int64_t> certificateNotAfter(std::span<const std::byte> certificate) noexcept {
    const std::optional<der::Element> outer = der::next(certificate);
    if (!outer || outer->tag != der::kSequence) return std::nullopt;
    const std::optional<der::Element> tbs = der::next(outer->contents);
    if (!tbs || tbs->tag != der::kSequence) return std::nullopt;

    std::optional<der::Element> field = der::next(tbs->contents);
    if (field && field->tag == der::kVersion) field = der::next(field->rest);
    if (!field || field->tag != der::kInteger) return std::nullopt;  // serialNumber
    field = der::next(field->rest);
    if (!field || field->tag != der::kSequence) return std::nullopt;  // signature
    field = der::next(field->rest);
    if (!field || field->tag != der::kSequence) return std::nullopt;  // issuer
    const std::optional<der::Element> validity = der::next(field->rest);
    if (!validity || validity->tag != der::kSequence) return std::nullopt;

    const std::optional<der::Element> notBefore = der::next(validity->contents);
    if (!notBefore || (notBefore->tag != der::kUtcTime && notBefore->tag != der::kGeneralizedTime)) {
        return std::nullopt;
    }
    const std::optional<der::Element> notAfter = der::next(notBefore->rest);
    if (!notAfter) return std::nullopt;
    return der::unixSeconds(*notAfter);
}

}  // namespace retropp::net::detail

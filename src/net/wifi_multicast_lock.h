#pragma once

// The Wi-Fi radio's filter on Android, lifted while a datagram socket is bound. The radio drops packets not
// addressed to the device itself — a network's broadcast and multicast traffic — unless a program holds the
// Wi-Fi multicast lock, so a datagram socket bound there holds it until it closes, and the filter returns when
// the last one has. Android-only.

#if defined(__ANDROID__)

namespace retropp::net::detail {

// One more datagram socket is bound. The lock is held from the first; a device with no Wi-Fi service, or a call
// the system refuses, leaves the socket bound and the lock not held.
void acquireWifiMulticast() noexcept;

// A datagram socket that acquired the lock has closed. The lock is released with the last one.
void releaseWifiMulticast() noexcept;

// Whether the lock is held.
[[nodiscard]] bool wifiMulticastHeld() noexcept;

}  // namespace retropp::net::detail

#endif  // __ANDROID__

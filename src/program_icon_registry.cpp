#include "retropp/icon.h"

namespace retropp::detail {

namespace {

// Constant-initialized, so a registration made from another file's static initializer before main() finds it ready.
constinit std::span<const std::uint8_t> registeredPng{};

}  // namespace

void registerProgramIcon(const std::uint8_t* png, std::size_t size) noexcept {
    registeredPng = std::span<const std::uint8_t>{png, size};
}

std::span<const std::uint8_t> programIconPng() noexcept { return registeredPng; }

}  // namespace retropp::detail

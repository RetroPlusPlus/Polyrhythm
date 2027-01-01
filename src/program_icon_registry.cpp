#include "retropp/icon.h"

namespace retropp::detail {

namespace {

// Constant-initialized, so a registration made from another file's static initializer before main() finds them ready.
constinit std::span<const std::uint8_t> registeredPng{};
constinit std::span<const AlternateIcon> registeredAlternates{};

}  // namespace

void registerProgramIcon(const std::uint8_t* png, std::size_t size) noexcept {
    registeredPng = std::span<const std::uint8_t>{png, size};
}

std::span<const std::uint8_t> programIconPng() noexcept { return registeredPng; }

void registerAlternateIcons(std::span<const AlternateIcon> icons) noexcept { registeredAlternates = icons; }

std::span<const std::uint8_t> alternateIconPng(std::string_view name) noexcept {
    for (const AlternateIcon& icon : registeredAlternates) {
        if (name == icon.name) return icon.png;
    }
    return {};
}

std::span<const AlternateIcon> alternateIconNames() noexcept { return registeredAlternates; }

}  // namespace retropp::detail

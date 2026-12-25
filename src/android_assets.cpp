// Reading a LoadFromPath asset on Android, through SDL's file stream (see android_assets.h).
#include "src/android_assets.h"

#include <cstddef>
#include <stdexcept>
#include <string>

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_stdinc.h>

namespace retropp::detail {

std::vector<std::uint8_t> readAssetFile(const std::filesystem::path& path, std::string_view caller) {
    std::size_t size = 0;
    void* const data = SDL_LoadFile(path.string().c_str(), &size);
    if (data == nullptr) {
        throw std::runtime_error(std::string{caller} + ": cannot open " + path.string() + ": " +
                                 SDL_GetError());
    }
    const auto* const first = static_cast<const std::uint8_t*>(data);
    std::vector<std::uint8_t> bytes(first, first + size);
    SDL_free(data);
    return bytes;
}

}  // namespace retropp::detail

#pragma once

#include <cstdint>
#include <filesystem>
#include <string_view>
#include <vector>

// Reading a LoadFromPath asset on Android. Engine-internal: every loader that reads a file at its logical
// path reads it through this there.
//
// An Android program's assets are inside its APK rather than in a directory beside it. SDL's file stream
// reaches them: given a relative path, it opens the file of that name in the app's internal storage if one
// is there, and otherwise the APK asset at that path. The asset root stays relative on Android, so the
// path a loader hands this is the asset's logical path itself.

namespace retropp::detail {

// The whole file at `path`, read through SDL's stream. Throws std::runtime_error naming `caller`, the path
// and SDL's error when the file cannot be opened or read.
[[nodiscard]] std::vector<std::uint8_t> readAssetFile(const std::filesystem::path& path,
                                                      std::string_view caller);

}  // namespace retropp::detail

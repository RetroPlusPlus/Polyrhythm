# Build & consume

How to build the platform, what targets it exposes, and how a game attaches it.

## Contents

- [Requirements](#requirements)
- [Targets](#targets)
- [Build modes](#build-modes)
  - [Build options](#build-options)
- [Consuming the platform](#consuming-the-platform)
  - [No per-asset build rules](#no-per-asset-build-rules)
  - [Registering code in a library](#registering-code-in-a-library)
- [Android](#android)
  - [Declaring a program](#declaring-a-program)
  - [What the Android build produces](#what-the-android-build-produces)
- [Versioning](#versioning)
- [Dependencies](#dependencies)
  - [Shader toolchain (build-time only)](#shader-toolchain-build-time-only)
- [License](#license)

## Requirements

Setting a machine up from nothing, on macOS, Windows or Linux? Follow
**[environment-setup.md](environment-setup.md)** — it installs each of these per-OS and ends with a
build you can verify. This section is the summary.

- CMake 3.28+
- A C++20 compiler: GCC 13+, Clang 16+, or MSVC 19.38+ (Visual Studio 2022 17.8+)
- Git — SDL3, SameBoy and Snaggletooth are submodules, so clone with `--recurse-submodules`
- A shader toolchain (build-time): `glslang` on Linux; `glslang` + `spirv-cross` on macOS; the
  Windows SDK's `dxc` on Windows. See the Shader toolchain note below.
- Android, from macOS or Linux: the Android SDK command-line tools with platform 35, build-tools 35, platform-tools and NDK 28.2.13676358, and a JDK 17 or later — see [environment-setup.md](environment-setup.md#android) and [Android](#android) below.

```sh
git clone --recurse-submodules <repo-url>
cd Polyrhythm
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

## Targets

| Target | Alias | Purpose |
|---|---|---|
| `retroppengine` | `retropp::engine` | The shipped library. Your game links this. |
| `retropp-testkit` | `retropp::testkit` | Test-tooling library. Link it only into test executables, never into a shipped game binary. |

The platform ships **as source** — there is no precompiled-binary distribution. The whole public
API is in the `retropp` namespace under `include/retropp/`.

## Build modes

The same source supports three configurations:

1. **Standalone** — configure the platform as the top-level CMake project (the commands
   above). This builds the platform library plus its own unit tests and the runnable examples
   (`hello_world`, `controller_scrolling`, `beach_demo`, `layer_transparency_demo`, …). This is the
   mode the platform is developed and CI-tested in.
2. **As a subproject** — a consuming game adds the platform with `add_subdirectory(engine)`
   and links `retropp::engine`. The platform's own tests are **off by default** in this mode, so a
   consumer's `ctest` shows only the consumer's tests. A consumer that wants the platform's test
   tooling links `retropp::testkit` into its own test target.
3. **Platform + game as one binary** — the subproject mode above, with the game's executable linking `retropp::engine` directly, produces a single self-contained binary per platform (an `.app` on macOS, an APK on Android, etc.). There is no runtime dependency to install separately.

### Build options

| Option | Default | Effect |
|---|---|---|
| `RETROPP_BUILD_TESTS` | ON when the platform is top-level | Build the platform's own unit tests (fetches GoogleTest). |
| `RETROPP_BUILD_EXAMPLES` | ON when the platform is top-level | Build the runnable example hosts. |

Both default off when the platform is a subproject, so a consuming build pulls no test dependency and
compiles none of the platform's examples. Override either explicitly, e.g.
`cmake -S . -B build -DRETROPP_BUILD_TESTS=OFF`.

## Consuming the platform

The intended topology: each consuming game attaches this repository as a **git submodule** in its
own tree (e.g. `your-game/engine/`). The game's CMake references it with
`add_subdirectory(engine)` and links the platform target:

```cmake
add_subdirectory(engine)          # the Polyrhythm submodule
target_link_libraries(your-game PRIVATE retropp::engine)
```

Fork only if you need to carry your own changes: the submodule then points at your fork
instead of this repository, your changes stay first-class in your own history, and upstream merges
remain available. Nothing else about the topology differs.

### No per-asset build rules

A game writes no CMake to ship its assets, shaders, data files, or VM routines. The platform scans each
linking target's own sources and acts on what the code declares: an image, chiptune routine or
data file marked `Embed` is baked into the binary, one marked `LoadFromPath` is copied beside it, and
every custom shader registered by path is compiled to the platform's GPU bytecode — automatically, per
target. Adding a *new* asset, routine, or shader registration requires re-running CMake (the scan is
a configure-time read of the source). See [assets-and-embedding.md](assets-and-embedding.md) and
[rendering.md](rendering.md).

### Registering code in a library

Putting the registering code in a library and reducing the executable to `main` is a supported layout,
and the usual one when a test binary links the same code as the game:

```cmake
add_library(mygame-lib STATIC src/world.cpp src/audio.cpp)   # the register* calls live here
target_link_libraries(mygame-lib PRIVATE retropp::engine)

add_executable(mygame src/main.cpp)
target_link_libraries(mygame PRIVATE mygame-lib)
```

The scan runs on `mygame-lib`, bakes what its sources declare, and the results reach `mygame` with no
extra link settings — no whole-archive flag, no `--no-as-needed`, nothing on the consumer's side. Each
scanned target's baked symbols are named after that target, so a library and an executable that both
carry embedded assets keep their own.

Behind that guarantee: the scan emits one generated registry per kind, each a static initializer that
nothing references, and an archive member is only linked when some symbol needs it. The platform gives
each generated registry an anchor symbol and puts a matching link option on the library's interface, so
consumers pull in exactly those members. Adding a fourth registry to the build means anchoring it the
same way — `retropp_anchor_registry` in the platform's `CMakeLists.txt`.

## Android

Android is a configure of the same tree under the NDK's toolchain file, run from macOS or Linux. Setting the machine up — the SDK, the NDK, a JDK and an emulator — is [environment-setup.md § Android](environment-setup.md#android).

```sh
# SDK is the Android SDK root, e.g. ~/Library/Android/sdk
cmake -S . -B build-android -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$SDK/ndk/28.2.13676358/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=24 -DANDROID_HOME="$SDK"
cmake --build build-android
```

The floor is API 24: a configure with a lower `ANDROID_PLATFORM` stops with an error naming it. `ANDROID_HOME` is the SDK root, given on the command line or taken from the environment variable of that name. A missing tool stops the configure, naming it, and for a piece of the SDK the `sdkmanager` package that provides it.

### Declaring a program

`retropp_add_program` declares a program, and the call reads the same on every platform:

```cmake
retropp_add_program(my-game PACKAGE com.mystudio.mygame LABEL "My Game" SOURCES src/main.cpp src/world.cpp)
target_link_libraries(my-game PRIVATE retropp::engine)
```

On macOS, Windows and Linux it is `add_executable(my-game src/main.cpp src/world.cpp)` and nothing more — linking the platform, the language standard and the warnings stay your own lines, as with any target. On Android it declares the shared library `libmy-game.so` that SDL's activity loads, links the platform's entry into it (SDL calls the entry, and the entry calls your `main()`), and packages it as an APK. `PACKAGE` is the Android application id, required on every platform so the call is identical everywhere; `LABEL` is the name the launcher shows, the target name when omitted. Your `main()` is the same function on every platform.

An `add_executable` target keeps building on Android as a plain executable; it is not packaged, and Android does not start it.

### What the Android build produces

For each program, `cmake --build build-android` writes `build-android/android/<target>.apk`, signed with the build tree's debug key (`build-android/android/debug.keystore`, generated on the first build). Two targets beside it reach a connected device or a running emulator:

```sh
cmake --build build-android --target install-my-game     # adb install -r build-android/android/my-game.apk
cmake --build build-android --target start-my-game       # adb shell am start -W -n com.mystudio.mygame/.MainActivity
```

`main(argc, argv)` receives `app_process` as `argv[0]`, followed by the string array the launching intent carries as `args`. Started from the launcher or by `start-<target>`, a program receives no more than `argv[0]`; to pass arguments, start it with `adb`:

```sh
adb shell am start -W -n com.mystudio.mygame/.MainActivity --esa args first,second
```

`am` splits the array at every comma, and keeps the backslash of an escaped one, so an argument cannot hold a comma. What a program prints to stdout and stderr is in `adb logcat` under the tags `stdout` and `stderr`, a line at a time, and `retropp: main returned <N>` closes its log when `main` returns.

What goes into the APK:

- **The manifest.** One activity, full screen, kept across rotation; the vibration, network and Wi-Fi multicast permissions, the last so a datagram socket hears its network.
- **One library.** SDL, the platform, the C++ runtime and the game are linked statically into `lib/arm64-v8a/lib<target>.so`. It exports only the names SDL's activity resolves (`SDL_main`, `JNI_OnLoad` and SDL's `Java_*` functions), so the linker drops everything those do not reach, and a Release build carries no debug information. The program's temp directory (`TMPDIR`, `std::filesystem::temp_directory_path()`) is the app's cache directory.
- **Assets.** The [asset scan](assets-and-embedding.md) puts each LoadFromPath file in the APK's `assets/` tree at its logical path, and the loaders read it there through SDL's file stream; an Embed asset is baked into the library, as on every platform. A relative `assetRoot` stays relative on Android, and an absolute one is used as it is.
- **Shaders.** Compiled to SPIR-V by the build machine's `glslang`; SDL's GPU runs them on Vulkan.
- **SNES code.** The 65816 and SPC700 assemblers an Embed routine or the SNES sound driver runs at build time are the build machine's own, built by the configure under `build-android/host-tools/`.

**Leaving the screen.** When the program leaves the screen the platform parks every machine, lands every battery save and tells the game; when it returns nothing is owed — [platform-and-windowing.md § Leaving the screen and coming back](platform-and-windowing.md#leaving-the-screen-and-coming-back).

**The screen.** The window is the screen: the picture is drawn inside its safe area, the window verbs answer the screen, the system bars are the window's chrome and `suppressNativeWindowChrome` hides them, and the screen turns as the device does unless the game holds one orientation — [platform-and-windowing.md § The window on Android: the screen](platform-and-windowing.md#the-window-on-android-the-screen).

**Touch.** Every finger on the screen is on the seam in the picture's pixels, the first finger is the pointer, and a touch gesture binds as an action like a key — [input.md § Touch](input.md#touch). The engine's virtual controls — buttons, a D-pad and a stick — are placed for the screen's shape and driven by the fingers ([input.md § Virtual controls](input.md#virtual-controls)).

The platform's test program builds for Android as the APK `retroppengine-tests.apk`, carrying its fixtures, and the Android build tree's `ctest` installs it on the connected device or emulator and runs it there: `ctest --test-dir build-android -E 'HoldsHardwareCadenceLive|NetTlsTrustRoots'` runs the cases in one process on the device and the example programs one by one, `-R HoldsHardwareCadenceLive` the two cadence programs, `-R NetTlsTrustRoots` the trust-root cases — each program's output is read from the log and written under `build-android/android/logs/`. Running a program's test row this way takes CMake 3.29 or later. On Android a TLS stream does not come up: `tlsClient` and `tlsServer` answer `Status::Other`, as does `open` with a `TlsClientConfig` once its connection is made, and the configure prints `TLS stack: none`; the cases that secure a stream skip there, saying so.

In this repository `hello_world` and every example in its own directory are programs, each packaged as `org.retropp.examples.<name>`.

## Versioning

`retropp::version()` (declared in `retropp/version.h`) returns the platform's semantic version as a
`std::string_view` — e.g. `"0.1.0-dev"`, where `-dev` marks an unreleased working tree; never empty.
It's an identity stamp a consumer can log or display, and carries no behavior.

## Dependencies

- **[SDL3](https://github.com/libsdl-org/SDL)** — the platform/window/GPU/audio boundary, vendored
  as a submodule at `third_party/sdl/`, built statically from source and linked into the platform.
  zlib license; pulled transitively with `--recurse-submodules`.
- **[SameBoy](https://github.com/LIJI32/SameBoy)** — vendored as a submodule at
  `third_party/sameboy/`, pinned to a tagged release. The reference Game Boy / Game Boy Color core:
  the runtime VM backend runs on it (see [vm-and-routines.md](vm/vm-and-routines.md)).
  MIT-licensed; pulled transitively with
  `--recurse-submodules`. No `GB_*` symbol reaches a public header — consumers link it transitively
  but never see it.
- **[Snaggletooth](https://github.com/etroimcasso/Snaggletooth)** — vendored as a submodule at
  `third_party/snaggletooth/`, pinned by commit. A clean-room SNES implementation: the SNES core
  runs on its machine (see [co-execution.md](vm/co-execution.md)), and its two assemblers are linked
  only by the tests and the SNES examples, which assemble their cartridges in process.
  MIT-licensed; pulled transitively with `--recurse-submodules`. No `snaggletooth::` symbol reaches
  a public header — a game that names the SNES links it transitively and never sees it, and one
  that does not carries none of it.
- **[lodepng](https://github.com/lvandeve/lodepng)** — the PNG decoder for image ingestion (see
  [images-and-transparency.md](images-and-transparency.md)). Vendored as single-file source at
  `third_party/lodepng/` (pinned upstream commit), compiled into the platform as its own
  warning-isolated static target — no submodule, no separate build. zlib/MIT.
- **[dr_wav](https://github.com/mackron/dr_libs)** + **[stb_vorbis](https://github.com/nothings/stb)** —
  the audio-pack decoders (WAV / OGG Vorbis) for PCM audio packs (see [audio.md](audio.md)). Vendored as
  single-file source at `third_party/dr_libs/` + `third_party/stb/` (dr_wav v0.14.6, stb_vorbis v1.22),
  compiled into the platform as one warning-isolated static target (`retropp-audiodecode`) and linked
  PRIVATE — no submodule, no separate build. Public domain / MIT-0.
- **[GoogleTest](https://github.com/google/googletest)** — fetched at configure time **only**
  when the platform's own tests are built (`RETROPP_BUILD_TESTS`). Never part of a shipped game binary.

### Shader toolchain (build-time only)

Shaders are authored once in HLSL and **compiled to the running platform's native format at build
time** — `glslang` (+ `spirv-cross` and the Metal toolchain producing a precompiled `metallib` on
macOS) for SPIR-V/metallib, the Windows SDK's `dxc` for DXIL (see
[rendering.md](rendering.md) and `shaders/README.md`). These tools are dependencies of *building the
platform*, not of the shipped binary — the build embeds the compiled bytecode and the shipped game
needs nothing. A missing shader tool fails the CMake configure with an install hint
(`brew install glslang spirv-cross` + `xcodebuild -downloadComponent MetalToolchain` / `apt install glslang-tools` / the Windows SDK's `dxc`).

The shipped binary carries only the platform's own code plus the embedded shader bytecode and the
statically-linked SDL3 / lodepng / audio-decoder (dr_wav + stb_vorbis) objects and the cores the game
names (SameBoy, Snaggletooth). There is no runtime third-party dependency to install.

## License

Polyrhythm is source-available commercial software: **PolyForm Noncommercial 1.0.0** for
noncommercial use, plus a separate **commercial license** for any commercial use. See
`LICENSING.md` and `LICENSE` at the repository root. Vendored dependencies retain their own
licenses.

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
- [iOS](#ios)
  - [What the iOS build produces](#what-the-ios-build-produces)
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
- iOS, from macOS: Xcode 27 or later with the iOS SDK and its Metal toolchain component — see [environment-setup.md](environment-setup.md#ios) and [iOS](#ios) below.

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
3. **Platform + game as one binary** — the subproject mode above, with the game's executable linking `retropp::engine` directly, produces a single self-contained binary per platform (an `.app` on macOS and iOS, an APK on Android, etc.). There is no runtime dependency to install separately.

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

On macOS, Windows and Linux it is `add_executable(my-game src/main.cpp src/world.cpp)` — linking the platform, the language standard and the warnings stay your own lines, as with any target — with, on Linux and Windows, the program's icon baked in when it declares one, and on all three its named icons. On Android it declares the shared library `libmy-game.so` that SDL's activity loads, links the platform's entry into it (SDL calls the entry, and the entry calls your `main()`), and packages it as an APK. `PACKAGE` is the Android application id, required on every platform so the call is identical everywhere; `LABEL` is the name the launcher shows, the target name when omitted. Your `main()` is the same function on every platform.

The program's version, its icon and its named icons are declared on the same line:

```cmake
retropp_add_program(my-game PACKAGE com.mystudio.mygame LABEL "My Game"
                    VERSION 1.2.0 ICON art/icon.png APPLE_ICON art/icon.icns
                    ALTERNATE_ICONS art/night.png art/festival.png
                    APPLE_ALTERNATE_ICONS art/night.icns
                    SOURCES src/main.cpp src/world.cpp)
```

**`VERSION`** is the program's version: one to four whole numbers separated by periods, `major[.minor[.patch[.tweak]]]`, with major from 0 to 2099 and the others from 0 to 99. A program that declares none takes its project's version, the `PROJECT_VERSION` of the calling directory (`project(my-game VERSION 1.2.0)`), and the configure stops, naming the program, when neither gives one. The build reads the version into one whole number that grows with every later version, `major × 1000000 + minor × 10000 + patch × 100 + tweak` — `1.2.0` is 1020000 and `1.2.0.1` is 1020001 — and the APK and the iOS bundle carry both ([What the Android build produces](#what-the-android-build-produces), [What the iOS build produces](#what-the-ios-build-produces)). The target carries the three forms as its properties `RETROPP_VERSION` (the version as declared), `RETROPP_VERSION_SHORT` (`major.minor.patch`, an absent part 0) and `RETROPP_VERSION_CODE` (the number).

**`ICON`** is the program's icon, one square PNG of 1024 × 1024 pixels. **`APPLE_ICON`** is its icon on Apple platforms, a PNG of 1024 × 1024 pixels or an ICNS file, and `ICON` stands in for it where it is absent. Each is a path relative to the calling directory or absolute, and each is optional. The configure checks both on every platform and stops for a file that is missing, is of another kind or has another size, naming what it found; a changed file reconfigures. The build scales the picture to the sizes each platform reads with `retropp-iconscale`, a tool of the platform's own, built for the build machine the first time a rendition needs it — on Android and iOS under the build tree's `host-tools/iconscale/`:

| Platform | What the build does with the icon | What it does with each named icon |
|---|---|---|
| Linux, Windows | `ICON` at 256 pixels, baked into the program: the window, and on Windows its taskbar button, shows it from the first frame | its file at 256 pixels, baked in beside it |
| macOS | nothing: the Dock tile shows the application's own icon, and a picture the game hands the window shows there while the program runs | its file at 256 pixels, baked into the program for the Dock tile |
| Android | `ICON` as the launcher icon at each screen density, and as the adaptive icon's foreground over a black background | its file as a launcher icon and an adaptive icon of its own, with a launcher entry of its name |
| iOS | `APPLE_ICON`, or `ICON` where it is absent, as the home-screen icon | its `APPLE_ALTERNATE_ICONS` file, or its `ALTERNATE_ICONS` file where there is none, as a home-screen icon of its own |

**`ALTERNATE_ICONS`** are the program's named icons, the ones a game shows by name while it runs: each a square PNG of 1024 × 1024 pixels, a path relative to the calling directory or absolute, checked as `ICON` is. An icon's name is its file's name without the extension — `art/night.png` is `night` — and is lowercase letters, digits and underscores, beginning with a letter. **`APPLE_ALTERNATE_ICONS`** are the same icons on Apple platforms, each a PNG of 1024 × 1024 pixels or an ICNS file, standing in for the `ALTERNATE_ICONS` file of its name. The configure stops, naming the file, for a name outside the rule, for two files with one name, for an `APPLE_ALTERNATE_ICONS` file whose name `ALTERNATE_ICONS` does not declare, so a game names one set of icons on every platform, and for `ALTERNATE_ICONS` without `ICON`, since a named icon is an alternative to the program's own. The target carries them as its properties `RETROPP_ALTERNATE_ICONS` and `RETROPP_APPLE_ALTERNATE_ICONS`, each a list of `<name>=<absolute path>`.

A game changes the icon while it runs, and shows a named icon by its name, through the window — [platform-and-windowing.md § The window: `Window`](platform-and-windowing.md#the-window-window). `examples/program_icon` declares `ICON` and two named icons, `purple` and `red`: it changes the icon every second, and N, or a tap on a touchscreen, steps through the named icons.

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

- **The manifest.** The program's activity, full screen, kept across rotation; the program's version, its number as `versionCode` and the version itself as `versionName`; the vibration, network and Wi-Fi multicast permissions, the last so a datagram socket hears its network; and with an icon, the launcher icon. With named icons the launcher's entries are activity aliases, one per icon, each with its icon and the launcher's intent filter: `<package>.ProgramIcon` for the program's own icon, enabled, and `<package>.ProgramIcon_<name>` for each named icon, disabled. Every alias starts `<package>.IconActivity`, a launch activity that shows nothing, starts the program's activity with the launching intent's extras and finishes, so the program runs in its own activity's task and keeps running while its icon changes. The program's activity then carries no launcher filter, and `start-<target>` and `am start -n <package>/.MainActivity` start it directly.
- **The icon.** With `ICON`, the launcher icon at 48, 72, 96, 144 and 192 pixels for the five screen densities, which Android 7 shows, and the adaptive icon Android 8 and later show: the picture across the whole of its 108 dp foreground at each density, over a black background. The launcher cuts the adaptive icon to its own shape and shows the middle 66 dp of it, so the outer part of the picture falls outside what the launcher shows. Each named icon has the same renditions of its own beside them — `icon_<name>.png` at the five densities, its foreground `icon_<name>_foreground.png`, and its adaptive icon `mipmap-anydpi-v26/icon_<name>.xml` — over the one black background.
- **One library.** SDL, the platform, the C++ runtime and the game are linked statically into `lib/arm64-v8a/lib<target>.so`. It exports only the names SDL's activity resolves (`SDL_main`, `JNI_OnLoad` and SDL's `Java_*` functions), so the linker drops everything those do not reach, and a Release build carries no debug information. The program's temp directory (`TMPDIR`, `std::filesystem::temp_directory_path()`) is the app's cache directory.
- **Assets.** The [asset scan](assets-and-embedding.md) puts each LoadFromPath file in the APK's `assets/` tree at its logical path, and the loaders read it there through SDL's file stream; an Embed asset is baked into the library, as on every platform. A relative `assetRoot` stays relative on Android, and an absolute one is used as it is.
- **Shaders.** Compiled to SPIR-V by the build machine's `glslang`; SDL's GPU runs them on Vulkan.
- **SNES code.** The 65816 and SPC700 assemblers an Embed routine or the SNES sound driver runs at build time are the build machine's own, built under `build-android/host-tools/` during the build.

**Leaving the screen.** When the program leaves the screen the platform parks every machine, lands every battery save and tells the game; when it returns nothing is owed — [platform-and-windowing.md § Leaving the screen and coming back](platform-and-windowing.md#leaving-the-screen-and-coming-back).

**The screen.** The window is the screen: the picture is drawn inside its safe area, the window verbs answer the screen, the system bars are the window's chrome and `suppressNativeWindowChrome` hides them, and the screen turns as the device does unless the game holds one orientation — [platform-and-windowing.md § The window on Android: the screen](platform-and-windowing.md#the-window-on-android-the-screen).

**Touch.** Every finger on the screen is on the seam in the picture's pixels, the first finger is the pointer, and a touch gesture binds as an action like a key — [input.md § Touch](input.md#touch). The engine's virtual controls — buttons, a D-pad and a stick — are placed for the screen's shape and driven by the fingers ([input.md § Virtual controls](input.md#virtual-controls)).

The platform's test program builds for Android as the APK `retroppengine-tests.apk`, carrying its fixtures, and the Android build tree's `ctest` installs it on the connected device or emulator and runs it there: `ctest --test-dir build-android -E 'HoldsHardwareCadenceLive|NetTlsTrustRoots'` runs the cases in one process on the device and the example programs one by one, `-R HoldsHardwareCadenceLive` the two cadence programs, `-R NetTlsTrustRoots` the trust-root cases — each program's output is read from the log and written under `build-android/android/logs/`. Running a program's test row this way takes CMake 3.29 or later. TLS on Android runs through the device's own provider, and the configure prints `TLS stack: javax.net.ssl (the device's provider)` ([networking.md](networking.md)).

In this repository `hello_world` and every example in its own directory are programs, each packaged as `org.retropp.examples.<name>`.

## iOS

iOS is CMake's iOS platform configure of the same tree, run from macOS, for a device or for the Simulator. Setting the machine up — Xcode, the Metal toolchain, a device and the signing it takes — is [environment-setup.md § iOS](environment-setup.md#ios).

```sh
# a device: TEAM is the Apple Developer team the development certificate and provisioning profile belong to,
# DEVICE the device as `xcrun devicectl list devices` prints its identifier or name
cmake -S . -B build-ios -G Ninja -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphoneos \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=18.0 \
  -DRETROPP_IOS_TEAM="$TEAM" -DRETROPP_IOS_DEVICE="$DEVICE"
cmake --build build-ios

# the Simulator: no team and no device
cmake -S . -B build-ios-sim -G Ninja -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphonesimulator \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=18.0
cmake --build build-ios-sim
```

The floor is iOS 18: a configure with a lower `CMAKE_OSX_DEPLOYMENT_TARGET` stops with an error naming it. The deployment target reaches the compiler only when it is set before the first `project()`, so a game whose own `project()` is the top level passes `-DCMAKE_OSX_DEPLOYMENT_TARGET` on its configure line; the platform configured as the top-level project takes 18.0 when the line names none.

`retropp_add_program` is the one declaration on iOS, as on Android ([Declaring a program](#declaring-a-program)). On iOS it makes the program an app bundle and links the platform's entry into it: the program starts at the entry, which hands the process to UIKit through SDL, and SDL calls your `main()` once the app has launched. `PACKAGE` is the bundle identifier. An `add_executable` target builds on iOS as a bundle with CMake's default Info.plist, unsigned; it is not installed or started.

### What the iOS build produces

For each program, `cmake --build` writes `<target>.app` where the desktop build writes the program's executable — `build-ios/examples/retropp-hello-world.app` for `hello_world`. Its Info.plist is written from `PACKAGE`, `LABEL` and `VERSION`: the bundle identifier and the name the home screen shows, the version's `major.minor.patch` as `CFBundleShortVersionString` and its number as `CFBundleVersion`, the deployment target as the minimum iOS, iPhone and iPad in every orientation, the sentence iOS shows the player the first time the program reaches the local network, and with an icon the home-screen icon's renditions, named in `CFBundleIcons` and `CFBundleIcons~ipad`, each named icon's under `CFBundleAlternateIcons` in both.

**Signing.** For the Simulator the bundle is signed ad hoc. For a device it embeds a development provisioning profile and is signed with a development identity, both the team's; the configure resolves each one it is not given and prints what it uses:

| Variable | When it is not given |
|---|---|
| `RETROPP_IOS_TEAM` | the configure stops, naming it |
| `RETROPP_IOS_SIGNING_IDENTITY` | the keychain's valid `Apple Development` identity whose certificate names the team as its organizational unit |
| `RETROPP_IOS_PROVISIONING_PROFILE` | the newest profile in `~/Library/Developer/Xcode/UserData/Provisioning Profiles` that belongs to the team and whose application identifier is a wildcard, `<team>.*` or `<team>.<prefix>.*` |

The bundle's entitlements are the application identifier `<team>.<PACKAGE>`, the team, and `get-task-allow`, which lets a debugger attach. This is a development signature, as the Android build's APK carries a debug key; signing a game for distribution — the App Store, TestFlight, ad hoc — is the game's own step.

Two targets beside each program reach the device `RETROPP_IOS_DEVICE` names, or the device booted in the Simulator:

```sh
cmake --build build-ios --target install-my-game       # xcrun devicectl device install app --device "$DEVICE" <bundle>
cmake --build build-ios --target start-my-game         # xcrun devicectl device process launch --device "$DEVICE" --console --terminate-existing com.mystudio.mygame
cmake --build build-ios-sim --target install-my-game   # xcrun simctl install booted <bundle>
cmake --build build-ios-sim --target start-my-game     # xcrun simctl launch --console-pty booted com.mystudio.mygame
```

A device is unlocked, with Developer Mode on; for the Simulator, Device Hub is open with a device booted ([environment-setup.md § Build and run on iOS](environment-setup.md#build-and-run-on-ios)). `start-<target>` keeps the program's console attached until the program ends: what it prints to stdout and stderr appears there, and `main returned <N>` closes it when `main` returns. A program closed from the app switcher ends without returning from `main`: on a device the console closes on `devicectl`'s *The app terminated with the exit code 0* or *App terminated due to signal 9*, and with the signal the target reports a failure. `start-<target>` passes no arguments; to pass them, start the program with the tool's own line, the arguments after the bundle identifier:

```sh
xcrun devicectl device process launch --device "$DEVICE" --console com.mystudio.mygame first second
xcrun simctl launch --console-pty booted com.mystudio.mygame first second
```

What goes into the bundle:

- **One executable.** SDL, the platform and the game are linked statically into `<target>.app/<target>`; the platform draws through SDL's GPU alone, so SDL carries no OpenGL ES.
- **The icon.** With `APPLE_ICON`, or `ICON` where it is absent, four renditions of the home-screen icon at the bundle's root beside the executable: `AppIcon60x60@2x.png` and `AppIcon60x60@3x.png`, 120 and 180 pixels, for iPhone, and `AppIcon76x76@2x~ipad.png` and `AppIcon83.5x83.5@2x~ipad.png`, 152 and 167 pixels, for iPad. iOS makes the smaller sizes it shows from them, rounds their corners and shows a transparent pixel as black. Each named icon has four renditions of its own beside them at the same sizes, from its `APPLE_ALTERNATE_ICONS` file or else its `ALTERNATE_ICONS` file: `AppIcon-<name>60x60@2x.png`, `AppIcon-<name>60x60@3x.png`, `AppIcon-<name>76x76@2x~ipad.png` and `AppIcon-<name>83.5x83.5@2x~ipad.png`. Of an ICNS file the build reads the largest rendition stored as a PNG, and a file that stores none stops the build, naming it.
- **Assets.** The [asset scan](assets-and-embedding.md) puts each LoadFromPath file inside the bundle at its logical path, beside the executable, and the loaders read it as they do on the desktop: the bundle is the program's base path and its working directory. An Embed asset is baked into the executable, as on every platform.
- **Shaders.** Compiled to metallibs for the SDK in use, `iphoneos` or `iphonesimulator`, by the build machine's Metal toolchain; the configure prints `Metal SDK: <sdk>`.
- **SNES code.** The 65816 and SPC700 assemblers an Embed routine or the SNES sound driver runs at build time are the build machine's own, built under `build-ios/host-tools/` during the build.
- **TLS.** SecureTransport, as on macOS; the configure prints `TLS stack: SecureTransport`.

**The Simulator.** SDL's GPU needs a Metal device of GPU family Apple3, and the Simulator's device is family Apple2, so a program that draws stops at the GPU device's creation there, the exception `SdlPlatform` throws carrying SDL's reason. The Simulator runs what does not draw — the test program's headless cases among it.

The platform's test program builds as `retroppengine-tests.app`, with `tests/fixtures` and `examples/assets` inside the bundle. The iOS build tree's `ctest` runs none of its cases; `install-retroppengine-tests` puts it on the device or the Simulator, and the tool's launch line runs it there, gtest's arguments after the bundle identifier:

```sh
xcrun devicectl device process launch --device "$DEVICE" --console org.retropp.tests --gtest_filter='NetTls.*'
```

In this repository `hello_world` and every example in its own directory are programs, each with the bundle identifier `org.retropp.examples.<name>`.

## Versioning

`retropp::version()` (declared in `retropp/version.h`) returns the platform's semantic version as a
`std::string_view` — e.g. `"0.1.0-dev"`, where `-dev` marks an unreleased working tree; never empty.
It's an identity stamp a consumer can log or display, and carries no behavior.

A program's own version is the one its declaration names, `retropp_add_program`'s `VERSION` or its project's version ([Declaring a program](#declaring-a-program)): the APK's manifest and the iOS bundle's Info.plist carry it, and the target carries it as `RETROPP_VERSION`, `RETROPP_VERSION_SHORT` and `RETROPP_VERSION_CODE`. `retropp::version()` is the platform's version, whichever program links it.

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

cmake_minimum_required(VERSION 3.28)
# The iOS floor is iOS 18. The deployment target reaches the compiler only when it is set before project(), so an
# iOS configure of this tree as the top-level project that names none takes 18.0 here; the check after project()
# refuses one below it.
if(CMAKE_SYSTEM_NAME STREQUAL "iOS" AND NOT CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "18.0" CACHE STRING "The iOS deployment target")
endif()
project(retropp-engine VERSION 0.1.0 LANGUAGES CXX C)
# Objective-C++ on Apple platforms, for the files that reach what Apple offers only to Objective-C: the window's
# display link (src/sdl_platform_display_link.mm), on macOS the Dock tile's icon (src/sdl_platform_dock_icon.mm) and
# on iOS the home screen's icon by name (src/sdl_platform_alternate_icon.mm). Enabled here, before any subdirectory, so every directory below sees it.
if(APPLE)
    enable_language(OBJCXX)
endif()
# Android is the NDK toolchain's configure of this same tree (ANDROID is set by the toolchain file). The
# floor is API 24, the first with getifaddrs, which the interface query uses. RetroppAndroid finds the SDK's
# tools and defines the APK steps retropp_add_program runs for every program on Android.
if(ANDROID)
    if(ANDROID_PLATFORM_LEVEL LESS 24)
        message(FATAL_ERROR "Polyrhythm on Android needs API 24 or later (getifaddrs); configure with "
                            "-DANDROID_PLATFORM=24 or higher.")
    endif()
    list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/android")
    include(RetroppAndroid)
    # No debug information in a Release build. The NDK's toolchain file puts -g in every compile's flags,
    # and sets them again at each project() a subdirectory declares, so -g0 goes after them as a compile
    # option, which every directory below inherits (the last -g option wins). retropp_add_program adds the
    # same to each program, whose sources may live in a consumer's own directory. The NDK's prebuilt C++
    # runtime archives carry debug information of their own, which no compile option reaches, so every link
    # drops the debug sections of every input. A Debug build keeps both.
    add_compile_options($<$<CONFIG:Release>:-g0>)
    add_link_options($<$<CONFIG:Release>:-Wl,--strip-debug>)
    # A program's entry on Android (src/android_entry.c), compiled once here, where C is enabled, and linked
    # into every program by retropp_add_program, so it reaches a game's program even when the game's own
    # project() names only CXX. It asks SDL for the app's cache directory, so it compiles against SDL's
    # headers; the program links SDL with the engine.
    add_library(retropp-android-entry OBJECT src/android_entry.c)
    target_link_libraries(retropp-android-entry PRIVATE SDL3::SDL3)
endif()
# iOS is CMake's iOS platform configure of this same tree, for a device (CMAKE_OSX_SYSROOT iphoneos) or the
# Simulator (iphonesimulator). The floor is iOS 18: a deployment target below it stops the configure here.
# RetroppIos resolves the signing and defines the bundle, install and start steps retropp_add_program runs for
# every program on iOS.
if(IOS)
    if(CMAKE_OSX_DEPLOYMENT_TARGET VERSION_LESS 18.0)
        message(FATAL_ERROR "Polyrhythm on iOS needs iOS 18 or later; configure with "
                            "-DCMAKE_OSX_DEPLOYMENT_TARGET=18.0 or higher.")
    endif()
    list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/ios")
    include(RetroppIos)
    # A program's entry on iOS (src/ios_entry.c), compiled once here, where C is enabled, and linked into every
    # program by retropp_add_program, which names its function the link's entry point. It hands the process to
    # UIKit through SDL, so it compiles against SDL's headers, with SDL_MAIN_HANDLED keeping the game's main().
    add_library(retropp-ios-entry OBJECT src/ios_entry.c)
    target_link_libraries(retropp-ios-entry PRIVATE SDL3::SDL3)
    target_compile_definitions(retropp-ios-entry PRIVATE SDL_MAIN_HANDLED)
endif()

# ── Lean by default: optimized + stripped ───────────────────────────────────────
# A binary that ships or runs is lean by default. With no explicit build type a
# single-config generator (Ninja / Makefiles) produces an UNoptimized, UNstripped
# binary — routinely ~2x the size. Default to Release when the caller sets nothing so
# a bare `cmake -S . -B build` clone-and-build is lean without any -D flags; multi-config
# generators (Visual Studio / Xcode) choose the config per build, so leave those alone.
# A debug build stays an explicit opt-in: -DCMAKE_BUILD_TYPE=Debug.
get_property(_retropp_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(NOT _retropp_multi_config AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type (default Release)" FORCE)
endif()

# Strip the symbol table from release binaries — nothing at runtime reads it, and it is
# dead weight in a shipped artifact. Gated to Release so a Debug build keeps its symbols.
# -Wl,-x discards local symbols (the link-time equivalent of `strip -x`), portable across
# Apple ld64 and GNU/LLVM ld. MSVC keeps symbols in a separate PDB (the .exe carries none),
# so it needs no strip; its dead-code fold (/OPT:REF /OPT:ICF) is set below.
if(NOT MSVC)
    add_link_options($<$<CONFIG:Release>:-Wl,-x>)
endif()

# The engine's own source tree, captured for the shader helpers that reference engine-internal build
# assets (the generator script + the effect preamble) even when a CONSUMING project calls them from its
# own directory. CMake FUNCTIONS inherit the CALLER's CMAKE_CURRENT_SOURCE_DIR, so a consumer calling
# retropp_autocompile_shaders() from its own root would otherwise resolve those paths against the
# consumer's tree, not ours. A CACHE INTERNAL var survives the add_subdirectory scope boundary to the
# call site (a plain set() would not). Equals CMAKE_CURRENT_SOURCE_DIR whenever the engine is the current
# directory (every in-tree example/test caller), so those callers resolve to the identical paths.
set(RETROPP_ENGINE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}" CACHE INTERNAL "Retro++ engine source tree")

# ── Build modes ────────────────────────────────────────────────────────────────
# A single root build serves three modes; the active mode follows from whether
# the engine is the top-level project and one cache option:
#
#   1. Engine alone        — engine is top-level (PROJECT_IS_TOP_LEVEL). Builds the
#                            engine + testkit + the engine's own tests. This is what
#                            the engine's standalone CI exercises.
#   2. Consumer data-level — engine not referenced at all. Nothing here builds; a
#                            consumer's engine-free data/test build links zero engine
#                            code. This build must never break that posture.
#   3. Engine + consumer   — a consumer calls add_subdirectory(engine). The shipped
#                            retropp::engine target is exposed for linking; the consumer
#                            opts into retropp::testkit for fidelity-harness tests. The
#                            engine's own tests are OFF by default when not top-level.
#
# Consumers that want harness tests link retropp::testkit regardless of this option;
# the testkit target is always defined.
option(RETROPP_BUILD_TESTS "Build the engine's own tests" ${PROJECT_IS_TOP_LEVEL})

# Emit build/compile_commands.json for clangd and any other LSP consuming the
# database. The .clangd file at the repo root points clangd at it.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ── ccache (optional build cache) ─────────────────────────────────────────────
# No-ops cleanly where ccache is absent; reuses the CI hosts' existing cache.
find_program(CCACHE_PROGRAM ccache)
if(CCACHE_PROGRAM)
    set(CMAKE_C_COMPILER_LAUNCHER   "${CCACHE_PROGRAM}")
    set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
endif()

# ── MSVC: correct __cplusplus value ───────────────────────────────────────────
if(MSVC)
    add_compile_options(/Zc:__cplusplus)
endif()

# ── Compiler floors ────────────────────────────────────────────────────────────
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS "13.0")
    message(FATAL_ERROR "GCC 13+ required (found ${CMAKE_CXX_COMPILER_VERSION})")
endif()
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS "16.0")
    message(FATAL_ERROR "Clang 16+ required (found ${CMAKE_CXX_COMPILER_VERSION})")
endif()
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS "19.38")
    message(FATAL_ERROR "MSVC 19.38+ (Visual Studio 2022 17.8+) required")
endif()

# ── Link-time dead-stripping (no unused code in any binary) ─────────────────────
# Every linked binary drops code it never references — third-party subsystems the
# program does not call (e.g. SDL's WAV/AIFF file loaders in a chiptune-only game),
# unused engine paths, and so on. Apple's linker strips at the atom level directly;
# the GNU/Clang and MSVC toolchains need per-function and per-data sections so the
# linker can drop each unused one individually. MSVC is checked first because it is
# also true for the clang-cl toolset used on Windows (which takes MSVC-style flags).
if(MSVC)
    add_compile_options(/Gy /Gw)              # function- and data-level COMDATs
    add_link_options(/OPT:REF /OPT:ICF)       # drop unreferenced; fold identical
elseif(APPLE)
    add_link_options(-Wl,-dead_strip)
    # And the same for dynamic libraries: a framework on a link line is recorded as a load command even
    # when nothing calls into it, which makes the dynamic loader map it at every start. This drops the
    # ones a binary never reaches — the OS TLS library being the one that matters, since a game that does
    # not network must not carry it. net_linkage_no_transport_symbols measures that it worked.
    add_link_options(-Wl,-dead_strip_dylibs)
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    add_compile_options(-ffunction-sections -fdata-sections)
    add_link_options(-Wl,--gc-sections)
    # And the same for shared libraries: one named on a link line is recorded as a DT_NEEDED entry even
    # when nothing calls into it, which makes the dynamic loader open it at every start. This drops the
    # ones a binary never reaches — the OS TLS library being the one that matters, since a game that does
    # not network must not carry it. net_linkage_no_transport_symbols measures that it worked.
    add_link_options(-Wl,--as-needed)
endif()

# ── Warning flags (clean-warnings bar from day one) ────────────────────────────
function(retropp_set_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    # Out-of-order designated initializers are ill-formed C++20. GCC rejects them outright; Clang
    # (incl. clang-cl) accepts them as an extension and only warns — which lets code that breaks the
    # GCC CI jobs compile clean locally. Promote the warning to an error so every compiler agrees.
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        if(MSVC)  # clang-cl takes native clang flags through /clang:
            target_compile_options(${target} PRIVATE /clang:-Werror=reorder-init-list)
        else()
            target_compile_options(${target} PRIVATE -Werror=reorder-init-list)
        endif()
    endif()
endfunction()

# Declared here rather than beside the example targets far below, because SDL's own configuration
# reads it: the Game Boy player example needs SDL's file dialog, and SDL is configured long before any
# example target exists. See the SDL_DIALOG line below.
option(RETROPP_BUILD_EXAMPLES "Build runnable example hosts" ${PROJECT_IS_TOP_LEVEL})

# ── SDL3 (vendored submodule) ──────────────────────────────────────────────────
# The project-locked platform boundary. Built statically from source so the engine
# links one self-contained binary; consumers inherit it transitively through
# retropp::engine. Subsystems are trimmed to what the engine uses — video + events +
# gamepad + audio (the audio sink's backend). Pinned in .gitmodules (release-3.4.10).
# Added SYSTEM so SDL's headers don't trip the engine's -Wpedantic bar.
set(SDL_SHARED       OFF CACHE BOOL "" FORCE)
set(SDL_STATIC       ON  CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_AUDIO        ON  CACHE BOOL "" FORCE)  # the audio sink's backend
set(SDL_CAMERA       OFF CACHE BOOL "" FORCE)
set(SDL_HAPTIC       OFF CACHE BOOL "" FORCE)
set(SDL_POWER        OFF CACHE BOOL "" FORCE)
# No FORCE — a consumer may opt in before add_subdirectory (native file picker, e.g. a port's
# first-start ROM selection); OFF stays the lean default for everyone who sets nothing. The examples
# are that opt-in in this tree: the Game Boy player asks for a ROM through the native picker, so
# building the examples brings the dialog in and a consumer building without them carries none of it.
if(RETROPP_BUILD_EXAMPLES)
    set(SDL_DIALOG   ON  CACHE BOOL "" FORCE)  # the player example needs it — not a preference
else()
    set(SDL_DIALOG   OFF CACHE BOOL "")
endif()
# On iOS the engine draws through SDL_GPU alone, so SDL's OpenGL ES support is off.
if(IOS)
    set(SDL_OPENGLES OFF CACHE BOOL "" FORCE)
endif()
add_subdirectory(third_party/sdl EXCLUDE_FROM_ALL SYSTEM)

# ── lodepng (vendored single-file PNG decoder) ────────────────────────────────
# Image ingestion's decoder. Built as its own static library so the
# engine's strict -Wall/-Wextra/-Wpedantic bar never applies to third-party source,
# and its header is SYSTEM so including it from image.cpp doesn't trip -Wpedantic.
# Linked PRIVATE into the engine: lodepng symbols never reach a public header, and a
# consumer links it transitively through the static engine lib. Pinned in
# third_party/lodepng/ (upstream commit ed6fe58, zlib/MIT). No submodule, no own build.
add_library(retropp-lodepng STATIC third_party/lodepng/lodepng.cpp)
target_include_directories(retropp-lodepng SYSTEM PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/third_party/lodepng>)
target_compile_features(retropp-lodepng PUBLIC cxx_std_20)

# ── Audio-pack decoders (vendored single-header WAV + OGG Vorbis) ──────────────
# The audio-pack backend's file decoders, built as their own static library so the engine's strict
# warning bar never applies to third-party source (the lodepng precedent). dr_wav and stb_vorbis are
# decode-from-memory; src/audio/pcm_decode.cpp is the only engine TU that includes their headers. Linked
# PRIVATE into the engine — no decoder symbol reaches a public header. STB_VORBIS_NO_STDIO drops its
# file-IO path (decode is from memory only); NO_PUSHDATA_API drops the streaming API the memory decoder
# does not use. Pinned in third_party/ (dr_wav v0.14.6, stb_vorbis v1.22 — public domain / MIT-0).
add_library(retropp-audiodecode STATIC
    third_party/dr_libs/dr_wav.c
    third_party/stb/stb_vorbis.c)
target_compile_definitions(retropp-audiodecode PUBLIC
    STB_VORBIS_NO_STDIO STB_VORBIS_NO_PUSHDATA_API)
target_include_directories(retropp-audiodecode SYSTEM PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/third_party/dr_libs>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb>)

# ── SameBoy core (vendored submodule — the VM backend's emulation core) ───────
# SameBoy's Game Boy / Game Boy Color core. Its Core/ is GNU C, so it
# builds as its own static library — never under the engine's C++ warning bar —
# with its headers SYSTEM so they never trip -Wpedantic, and linked PRIVATE into
# the engine so no GB_* symbol reaches a public header (the retropp-lodepng
# precedent above). The internal src/vm/ backend and the VM-host public API
# sit on it; consumers never see SameBoy. Pinned at v1.0.3 (208ba4a) in
# third_party/sameboy/.
#
# MSVC cl.exe cannot compile this GNU C (statement-expressions, __attribute__);
# the two Windows CI jobs build the whole engine with clang-cl, so the core
# compiles and links MSVC-ABI-compatibly.
set(RETROPP_SB "${CMAKE_CURRENT_SOURCE_DIR}/third_party/sameboy")

# The 15 Core files left after the GB_DISABLE_* set removes the 6 filtered ones
# (rewind, debugger, sm83_disassembler, symbol_hash, cheats, cheat_search). The
# list is explicit and auditable; the Windows compat shims below are globbed
# exactly as SameBoy's own Makefile does (never hardcode a subset — the link
# needs vasprintf from stdio.c).
set(RETROPP_SB_CORE
    apu camera display gb joypad mbc memory printer
    random rumble save_state sgb sm83_cpu timing workboy)
set(_retropp_sb_sources "")
foreach(_f IN LISTS RETROPP_SB_CORE)
    list(APPEND _retropp_sb_sources "${RETROPP_SB}/Core/${_f}.c")
endforeach()

add_library(retropp-sameboy STATIC ${_retropp_sb_sources})
# The engine's own C file beside the core's: it reads and writes the core's sound output stage, whose
# fields the core's header names for C alone and lays out by the definitions below. Built here so it
# is built with them.
target_sources(retropp-sameboy PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src/vm/gameboy/sameboy_state_extras.c")
set_target_properties(retropp-sameboy PROPERTIES C_STANDARD 11 C_EXTENSIONS ON)
# Core/ is PUBLIC so the internal src/vm/ backend (linking retropp-sameboy through
# the engine) resolves gb.h; SYSTEM so it never faces the engine warning bar. The
# PRIVATE link into retroppengine below keeps this usage requirement from reaching
# the engine's consumers.
target_include_directories(retropp-sameboy SYSTEM PUBLIC
    $<BUILD_INTERFACE:${RETROPP_SB}/Core>)
target_include_directories(retropp-sameboy SYSTEM PRIVATE "${RETROPP_SB}")
target_compile_definitions(retropp-sameboy PRIVATE
    GB_INTERNAL
    GB_DISABLE_TIMEKEEPING GB_DISABLE_REWIND GB_DISABLE_DEBUGGER
    GB_DISABLE_CHEATS GB_DISABLE_CHEAT_SEARCH
    GB_VERSION="1.0.3" GB_COPYRIGHT_YEAR="2025"
    _USE_MATH_DEFINES)

if(WIN32)
    # SameBoy's Windows compat shims — globbed as its Makefile does
    # (CORE_SOURCES += $(shell ls Windows/*.c)): the libc gaps clang-on-Windows
    # needs — vasprintf (stdio.c), dirent, crt, math, utf8 — plus random()->rand.
    file(GLOB _retropp_sb_win_shims "${RETROPP_SB}/Windows/*.c")
    target_sources(retropp-sameboy PRIVATE ${_retropp_sb_win_shims})
    target_include_directories(retropp-sameboy SYSTEM PRIVATE "${RETROPP_SB}/Windows")
    target_compile_definitions(retropp-sameboy PRIVATE random=rand)
else()
    target_compile_definitions(retropp-sameboy PRIVATE _GNU_SOURCE)
endif()

# Third-party C: never under the engine's warning bar.
if(MSVC)
    target_compile_options(retropp-sameboy PRIVATE /w)
else()
    target_compile_options(retropp-sameboy PRIVATE -w)
endif()

# ── Snaggletooth (vendored submodule — the SNES VM backend's core + assemblers) ──
# Snaggletooth's SNES machine and its two assemblers. MIT, C++20 stdlib only, no
# external dependencies. Added EXCLUDE_FROM_ALL so only the targets something links
# are built — a binary that names no SNES core builds none of it — and SYSTEM so its
# headers are not held to the engine's warning bar (the SameBoy and SDL precedent).
# The tool libraries are on so the 65816 and SPC700 assemblers exist as targets for
# test fixtures and examples to author cartridges from source; the test suite and the
# player stay off, the parent build running its own. The build type and the link-time
# dead-strip the engine sets reach it through the ordinary subdirectory inheritance.
set(SNAGGLETOOTH_BUILD_TOOLS  ON  CACHE BOOL "" FORCE)
set(SNAGGLETOOTH_BUILD_TESTS  OFF CACHE BOOL "" FORCE)
set(SNAGGLETOOTH_BUILD_PLAYER OFF CACHE BOOL "" FORCE)
# The engine hands Snaggletooth no GPU device, and Snaggletooth's shader compiles for the macOS SDK alone, so its
# GPU PPU is off on iOS.
if(IOS)
    set(SNAGGLETOOTH_GPU_PPU OFF CACHE BOOL "" FORCE)
endif()
add_subdirectory(third_party/snaggletooth EXCLUDE_FROM_ALL SYSTEM)

# The two assemblers on the build machine, for a cross build. The SNES sound driver's bakes and every Embed
# 65816 or SPC700 routine run an assembler at build time, and a cross build's own assemblers are built for
# the target, which the build machine cannot run. So a cross configure builds the two assemblers from the
# same Snaggletooth tree in a configure of its own under host-tools/, with no toolchain file and so with the
# build machine's own compiler, and with only those two targets and no GPU PPU. Snaggletooth's library, its
# two assembler libraries and its shader still build for the target, through the subdirectory added just
# before this block.
if(CMAKE_CROSSCOMPILING)
    include(ExternalProject)
    ExternalProject_Add(retropp-host-tools
        SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/snaggletooth"
        BINARY_DIR "${CMAKE_BINARY_DIR}/host-tools"
        CMAKE_ARGS -DCMAKE_BUILD_TYPE=Release
                   -DCMAKE_INSTALL_PREFIX=<INSTALL_DIR>
                   -DSNAGGLETOOTH_BUILD_TOOLS=ON
                   -DSNAGGLETOOTH_BUILD_TESTS=OFF
                   -DSNAGGLETOOTH_BUILD_PLAYER=OFF
                   -DSNAGGLETOOTH_GPU_PPU=OFF
        BUILD_COMMAND "${CMAKE_COMMAND}" --build <BINARY_DIR> --target cpu65816_asm spc700_asm
        BUILD_ALWAYS TRUE
        INSTALL_COMMAND ""
        BUILD_BYPRODUCTS "${CMAKE_BINARY_DIR}/host-tools/cpu65816_asm"
                         "${CMAKE_BINARY_DIR}/host-tools/spc700_asm")
endif()
# The assembler a build-time bake runs, and what the bake depends on: the target's own executable in a
# native build; in a cross build the host build's executable of that name and the step that builds it.
function(retropp_assembler _cli _exe_var _dep_var)
    if(CMAKE_CROSSCOMPILING)
        set(${_exe_var} "${CMAKE_BINARY_DIR}/host-tools/${_cli}" PARENT_SCOPE)
        set(${_dep_var} retropp-host-tools "${CMAKE_BINARY_DIR}/host-tools/${_cli}" PARENT_SCOPE)
    else()
        set(${_exe_var} "$<TARGET_FILE:${_cli}>" PARENT_SCOPE)
        set(${_dep_var} ${_cli} PARENT_SCOPE)
    endif()
endfunction()
# The icon scaler a rendition runs (tools/iconscale), and what the rendition depends on, added the first time a
# rendition asks for it, so a tree that declares no icon never configures it: in a native build the tool built in
# this tree; in a cross build the tool built for the build machine in a configure of its own under
# host-tools/iconscale, with the build machine's own compiler, as the assemblers are.
function(retropp_iconscale _exe_var _dep_var)
    get_property(_added GLOBAL PROPERTY RETROPP_ICONSCALE_ADDED)
    if(CMAKE_CROSSCOMPILING)
        set(_host_exe "${CMAKE_BINARY_DIR}/host-tools/iconscale/retropp-iconscale")
        if(NOT _added)
            include(ExternalProject)
            ExternalProject_Add(retropp-host-iconscale
                SOURCE_DIR "${RETROPP_ENGINE_SOURCE_DIR}/tools/iconscale"
                BINARY_DIR "${CMAKE_BINARY_DIR}/host-tools/iconscale"
                CMAKE_ARGS -DCMAKE_BUILD_TYPE=Release
                           -DCMAKE_INSTALL_PREFIX=<INSTALL_DIR>
                           "-DLODEPNG_SOURCE=${RETROPP_ENGINE_SOURCE_DIR}/third_party/lodepng/lodepng.cpp"
                BUILD_ALWAYS TRUE
                INSTALL_COMMAND ""
                BUILD_BYPRODUCTS "${_host_exe}")
            set_property(GLOBAL PROPERTY RETROPP_ICONSCALE_ADDED TRUE)
        endif()
        set(${_exe_var} "${_host_exe}" PARENT_SCOPE)
        set(${_dep_var} retropp-host-iconscale "${_host_exe}" PARENT_SCOPE)
    else()
        if(NOT _added)
            add_subdirectory("${RETROPP_ENGINE_SOURCE_DIR}/tools/iconscale" "${CMAKE_BINARY_DIR}/tools/iconscale"
                             EXCLUDE_FROM_ALL)
            set_property(GLOBAL PROPERTY RETROPP_ICONSCALE_ADDED TRUE)
        endif()
        set(${_exe_var} "$<TARGET_FILE:retropp-iconscale>" PARENT_SCOPE)
        set(${_dep_var} retropp-iconscale PARENT_SCOPE)
    endif()
endfunction()

# ── Build-time shader generation (per-platform native toolchain) ──────────────
# Every build compiles shaders/src/*.hlsl to the ONE format this platform's SDL_GPU
# backend runs, using the platform's native tools — nothing is cross-built and no
# bytecode is committed. gen_shader.py emits headers into the build tree under the
# exact include path the renderer already uses (shaders/generated/<stem>.h), with
# the same symbol surface as before; formats not built here are nullptr constants
# selectShader treats as absent.
#
#   macOS, iOS → metallib (spirv-cross SPIR-V→MSL, xcrun metal/metallib → lib)  brew install glslang spirv-cross
#   Linux      → SPIR-V   (glslang HLSL→SPIR-V)                                  apt install glslang-tools
#   Windows    → DXIL     (dxc, ships with the Windows SDK)
if(APPLE)
    set(RETROPP_SHADER_FORMAT metallib)
elseif(WIN32)
    set(RETROPP_SHADER_FORMAT dxil)
else()
    set(RETROPP_SHADER_FORMAT spirv)
endif()

set(RETROPP_SHADER_TOOL_ARGS "")
if(RETROPP_SHADER_FORMAT STREQUAL "dxil")
    # dxc lives in the Windows SDK bin dir, which is not on PATH outside a VS
    # developer prompt — search the installed SDK versions, host arch first,
    # newest SDK first. SDKs install tool dirs for FOREIGN architectures too, so
    # mere existence is not enough: every candidate is validated by running it
    # (an arm64 dxc.exe on an x64 host exists but cannot execute — observed on
    # the x64 CI runner, which selected it and died with "unknown error").
    if(CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "ARM64|aarch64")
        set(_retropp_dxc_arch arm64)
    else()
        set(_retropp_dxc_arch x64)
    endif()
    file(GLOB _retropp_sdk_bins
        "C:/Program Files (x86)/Windows Kits/10/bin/10.*/${_retropp_dxc_arch}")
    list(SORT _retropp_sdk_bins ORDER DESCENDING)
    function(retropp_dxc_runs out_var candidate)
        execute_process(COMMAND "${candidate}" --version
                        RESULT_VARIABLE _rc OUTPUT_QUIET ERROR_QUIET)
        if(NOT _rc EQUAL 0)
            set(${out_var} FALSE PARENT_SCOPE)
        endif()
    endfunction()
    find_program(RETROPP_DXC NAMES dxc
                 HINTS ${_retropp_sdk_bins}
                 VALIDATOR retropp_dxc_runs)
    if(NOT RETROPP_DXC)
        message(FATAL_ERROR "no runnable dxc found — install the Windows SDK's "
                            "${_retropp_dxc_arch} build tools (ships dxc) or put a "
                            "native dxc on PATH")
    endif()
    list(APPEND RETROPP_SHADER_TOOL_ARGS "-DDXC=${RETROPP_DXC}")
else()
    # HINTS cover Homebrew's install prefixes for runner services whose PATH
    # doesn't include them (launchd services commonly ship a minimal PATH).
    find_program(RETROPP_GLSLANG NAMES glslang glslangValidator
                 HINTS /opt/homebrew/bin /usr/local/bin)
    if(NOT RETROPP_GLSLANG)
        message(FATAL_ERROR "glslang not found — brew install glslang / apt install glslang-tools")
    endif()
    list(APPEND RETROPP_SHADER_TOOL_ARGS "-DGLSLANG=${RETROPP_GLSLANG}")
    if(RETROPP_SHADER_FORMAT STREQUAL "metallib")
        find_program(RETROPP_SPIRV_CROSS NAMES spirv-cross
                     HINTS /opt/homebrew/bin /usr/local/bin)
        if(NOT RETROPP_SPIRV_CROSS)
            message(FATAL_ERROR "spirv-cross not found — brew install spirv-cross")
        endif()
        list(APPEND RETROPP_SHADER_TOOL_ARGS "-DSPIRV_CROSS=${RETROPP_SPIRV_CROSS}")
        # Metal toolchain (metal + metallib) — shaders compile to a precompiled metallib
        # at BUILD time, never MSL source on the player's machine. Required: a configure
        # without it is a hard error, never a silent fallback to shipping MSL source.
        # Run `metal --version`, not `xcrun -f metal`: the shim resolves even when the
        # downloadable Metal Toolchain component is absent, so only executing it proves
        # the compiler is really present. The SDK is the sysroot's — macosx, iphoneos or
        # iphonesimulator — and the shaders compile against the same one.
        if(IOS)
            set(_retropp_metal_sdk "${RETROPP_IOS_SDK}")
        else()
            set(_retropp_metal_sdk macosx)
        endif()
        execute_process(COMMAND xcrun -sdk ${_retropp_metal_sdk} metal --version
                        RESULT_VARIABLE _retropp_metal_rc OUTPUT_QUIET ERROR_QUIET)
        if(NOT _retropp_metal_rc EQUAL 0)
            message(FATAL_ERROR
                "Metal toolchain cannot run (xcrun -sdk ${_retropp_metal_sdk} metal --version failed). "
                "Install it with: xcodebuild -downloadComponent MetalToolchain. Shaders compile at "
                "build time; there is no MSL-source fallback.")
        endif()
        list(APPEND RETROPP_SHADER_TOOL_ARGS "-DRETROPP_METAL_SDK=${_retropp_metal_sdk}")
        message(STATUS "Metal SDK: ${_retropp_metal_sdk}")
    endif()
endif()

# Promote the resolved shader format + tool paths to CACHE INTERNAL. Like RETROPP_ENGINE_SOURCE_DIR, these
# are consumed inside retropp_generate_shader / retropp_autocompile_shaders, which run in the CALLER's
# directory scope. The set()s above live in the engine's own scope, so a CONSUMING project calling the
# helper from its root would see them empty (→ `-DFORMAT=` → "unknown FORMAT"); the cache entries survive
# the add_subdirectory boundary to the consumer's call site. The engine's own in-tree calls run in this
# scope and use the directory-scope values directly, so they are unaffected.
set(RETROPP_SHADER_FORMAT "${RETROPP_SHADER_FORMAT}" CACHE INTERNAL "Retro++ platform shader bytecode format")
set(RETROPP_SHADER_TOOL_ARGS "${RETROPP_SHADER_TOOL_ARGS}" CACHE INTERNAL "Retro++ shader compiler tool paths")

# ── Engine-internal shared shader headers (shaders/common/*.hlsli) ────────────
# The engine's own shaders under shaders/src reach these through a real #include. Both HLSL frontends take
# an include search path — glslang -I<dir>, dxc -I <dir> — and gen_shader.cmake forwards INCLUDE to
# whichever one this platform runs. Nothing downstream needs it: spirv-cross, `metal` and `metallib`
# consume SPIR-V / MSL, by which point every #include is already resolved.
#
# Deliberately NOT shaders/include. Those three .hlsli files are GAME preambles that gen_shader.cmake
# textually PREPENDS to a custom shader; putting them on the search path would let a game #include
# declarations it has already been handed, and get a redefinition. Separate directories make that
# collision inexpressible rather than merely documented.
set(RETROPP_SHADER_INCLUDE_DIR "${RETROPP_ENGINE_SOURCE_DIR}/shaders/common"
    CACHE INTERNAL "Retro++ engine-internal shared shader header directory")
# Every shared header is a DEPENDS edge on every generated shader, so editing one retriggers its
# dependents. Deliberately coarse — a header edit rebuilds all shaders, not just the ones that include it.
# The alternative is per-shader depfiles from each frontend, which buys nothing at 29 shaders that compile
# in well under a second each, and costs a second dependency mechanism to keep correct across three
# toolchains. CONFIGURE_DEPENDS so adding a header is picked up without a manual cmake re-run.
file(GLOB RETROPP_SHADER_INCLUDES CONFIGURE_DEPENDS "${RETROPP_SHADER_INCLUDE_DIR}/*.hlsli")
set(RETROPP_SHADER_INCLUDES "${RETROPP_SHADER_INCLUDES}"
    CACHE INTERNAL "Retro++ shared shader headers — DEPENDS edges for every generated shader")

# Generate ONE HLSL shader to this platform's bytecode header (shaders/generated/<ns>.h in the build
# tree). The engine calls this for its own stems below; it is also the EXPOSED build-time hook a
# CONSUMING GAME uses for a custom shader stage — point it at the game's own
# .hlsl and it compiles through the same per-platform toolchain (no runtime compiler, no committed
# bytecode). STEM is the dotted name ("displace.frag", "ripple.frag") → namespace retropp::shaders::<ns>
# and the <ns>.h header the renderer/consumer #includes; SRC is the .hlsl path; OUT is the header path;
# HEADERS_VAR (optional) names a list variable in the caller's scope to append OUT to.
function(retropp_generate_shader)
    cmake_parse_arguments(_gs "BATCHED;GATHER;SPRITE;SPRITE_BELOW;EMISSION;EMISSION_EXTRACT;EMISSION_RECT;EMISSION_CONSUMER;HISTORY;HISTORY_BODY;HISTORY_CONSUMER;ADDITIVE;HISTORY_RECT;HISTORY_RECT_BELOW"
                          "STEM;SRC;OUT;HEADERS_VAR;PREAMBLE" "" ${ARGN})
    string(REGEX MATCH "[^.]+$" _stage "${_gs_STEM}")
    # Optional PREAMBLE (a custom shader's injected standard declarations): pass it through to the
    # generator and depend on it so editing it regenerates.
    set(_gs_preamble_arg "")
    set(_gs_preamble_dep "")
    if(_gs_PREAMBLE)
        set(_gs_preamble_arg "-DPREAMBLE=${_gs_PREAMBLE}")
        set(_gs_preamble_dep "${_gs_PREAMBLE}")
    endif()
    # Optional BATCHED / GATHER / SPRITE / SPRITE_BELOW, mutually exclusive: emit a second variant of a custom
    # shader with a different generated entry point (a distinct symbol <ns>_batched / <ns>_gather / <ns>_sprite
    # / <ns>_sprite_below) instead of the normal fullscreen variant. See gen_shader.cmake's BATCHED / GATHER /
    # SPRITE / SPRITE_BELOW blocks. The SPRITE variant inlines the body into the sprite fragment (sampleSource
    # reads the art); SPRITE_BELOW inlines it into the below sprite fragment (sampleSource reads the scene) —
    # each depends on its base fragment + preamble (passed through as SPRITE_BASE/SPRITE_PREAMBLE or
    # SPRITE_BELOW_BASE/SPRITE_BELOW_PREAMBLE).
    set(_gs_variant_arg "")
    set(_gs_variant_dep "")
    set(_gs_comment "Generating ${RETROPP_SHADER_FORMAT} shader header for ${_gs_STEM}")
    if(_gs_BATCHED)
        set(_gs_variant_arg "-DBATCHED=1")
        set(_gs_comment "Generating ${RETROPP_SHADER_FORMAT} BATCHED shader header for ${_gs_STEM}")
    elseif(_gs_GATHER)
        set(_gs_variant_arg "-DGATHER=1")
        set(_gs_comment "Generating ${RETROPP_SHADER_FORMAT} GATHER shader header for ${_gs_STEM}")
    elseif(_gs_SPRITE)
        set(_gs_sprite_base "${RETROPP_ENGINE_SOURCE_DIR}/shaders/src/sprite.frag.hlsl")
        set(_gs_sprite_preamble "${RETROPP_ENGINE_SOURCE_DIR}/shaders/include/retropp_sprite_effect.hlsli")
        set(_gs_variant_arg "-DSPRITE=1" "-DSPRITE_BASE=${_gs_sprite_base}"
                            "-DSPRITE_PREAMBLE=${_gs_sprite_preamble}")
        # An emission-consumer stage's Layer-scope sprite variant gets a sampleEmission() stub so its body
        # compiles (the Layer field read is wired at the Layer-scope surface).
        if(_gs_EMISSION_CONSUMER)
            list(APPEND _gs_variant_arg "-DEMISSION_CONSUMER=1")
        endif()
        set(_gs_variant_dep "${_gs_sprite_base}" "${_gs_sprite_preamble}")
        set(_gs_comment "Generating ${RETROPP_SHADER_FORMAT} SPRITE shader header for ${_gs_STEM}")
    elseif(_gs_SPRITE_BELOW)
        set(_gs_sb_base "${RETROPP_ENGINE_SOURCE_DIR}/shaders/src/sprite_below.frag.hlsl")
        set(_gs_sb_preamble "${RETROPP_ENGINE_SOURCE_DIR}/shaders/include/retropp_sprite_below_effect.hlsli")
        set(_gs_variant_arg "-DSPRITE_BELOW=1" "-DSPRITE_BELOW_BASE=${_gs_sb_base}"
                            "-DSPRITE_BELOW_PREAMBLE=${_gs_sb_preamble}")
        # An emission-consumer stage's below variant also gets sampleEmission() (reading its blurred field off
        # the emission atlas via the gate-lane index) — the injected block below its param loader.
        if(_gs_EMISSION_CONSUMER)
            list(APPEND _gs_variant_arg "-DEMISSION_CONSUMER=1")
        endif()
        set(_gs_variant_dep "${_gs_sb_base}" "${_gs_sb_preamble}")
        set(_gs_comment "Generating ${RETROPP_SHADER_FORMAT} SPRITE_BELOW shader header for ${_gs_STEM}")
    elseif(_gs_EMISSION_RECT)
        # The below WRITE variant (<ns>_emission_rect): the shader's emission() body injected into the
        # rect-instanced below extract fragment, authoring a Below-scope Custom lens's field over the field's
        # rect (sampleSource reads the SCENE). The engine cbuffer is stubbed by the rect preamble; the body's
        # own params load from the fx record lanes (the SPRITE loader).
        set(_gs_er_base "${RETROPP_ENGINE_SOURCE_DIR}/shaders/src/emission_extract_rect.frag.hlsl")
        set(_gs_er_preamble "${RETROPP_ENGINE_SOURCE_DIR}/shaders/include/retropp_emission_rect_effect.hlsli")
        set(_gs_variant_arg "-DEMISSION_RECT=1" "-DEMISSION_RECT_BASE=${_gs_er_base}"
                            "-DEMISSION_RECT_PREAMBLE=${_gs_er_preamble}")
        set(_gs_variant_dep "${_gs_er_base}" "${_gs_er_preamble}")
        set(_gs_comment "Generating ${RETROPP_SHADER_FORMAT} EMISSION_RECT shader header for ${_gs_STEM}")
    elseif(_gs_HISTORY_RECT OR _gs_HISTORY_RECT_BELOW)
        # The variants of a `// @retropp:history` stage that write its retained value for a sprite into the
        # sprite-history store: the stage's body injected into sprite_history.frag (HISTORY_RECT_BASE) with the
        # sprite preamble (sampleSource reads the art; <ns>_history_rect, Layer scope) or the below preamble
        # (sampleSource reads the scene; <ns>_history_rect_below, Below scope). EMISSION_CONSUMER gives an
        # emission-declared stage's fill its sampleEmission(), HISTORY_BODY retains its history() body, and
        # ADDITIVE retains an additive stage's delta. See gen_shader.cmake's HISTORY_RECT blocks.
        set(_gs_hr_base "${RETROPP_ENGINE_SOURCE_DIR}/shaders/src/sprite_history.frag.hlsl")
        if(_gs_HISTORY_RECT)
            set(_gs_hr_preamble "${RETROPP_ENGINE_SOURCE_DIR}/shaders/include/retropp_sprite_effect.hlsli")
            set(_gs_variant_arg "-DHISTORY_RECT=1" "-DHISTORY_RECT_BASE=${_gs_hr_base}"
                                "-DSPRITE_PREAMBLE=${_gs_hr_preamble}")
            set(_gs_comment "Generating ${RETROPP_SHADER_FORMAT} HISTORY_RECT shader header for ${_gs_STEM}")
        else()
            set(_gs_hr_preamble "${RETROPP_ENGINE_SOURCE_DIR}/shaders/include/retropp_sprite_below_effect.hlsli")
            set(_gs_variant_arg "-DHISTORY_RECT_BELOW=1" "-DHISTORY_RECT_BASE=${_gs_hr_base}"
                                "-DSPRITE_BELOW_PREAMBLE=${_gs_hr_preamble}")
            set(_gs_comment "Generating ${RETROPP_SHADER_FORMAT} HISTORY_RECT_BELOW shader header for ${_gs_STEM}")
        endif()
        if(_gs_EMISSION_CONSUMER)
            list(APPEND _gs_variant_arg "-DEMISSION_CONSUMER=1")
        endif()
        set(_gs_variant_dep "${_gs_hr_base}" "${_gs_hr_preamble}")
    elseif(_gs_EMISSION)
        # The MAIN fullscreen variant of an emission-declared stage: same <ns> symbol, compiled with the
        # emission binding (EmissionTexture t1/s1 + sampleEmission, RowDataTexture → t2) so main() can read
        # the field. PREAMBLE is passed independently below; this only adds the compile-time define.
        set(_gs_variant_arg "-DEMISSION=1")
        set(_gs_comment "Generating ${RETROPP_SHADER_FORMAT} EMISSION shader header for ${_gs_STEM}")
    elseif(_gs_EMISSION_EXTRACT)
        # The emission EXTRACT variant (<ns>_emission): the shader's emission() body as the entry, at the
        # stock single-sampler layout (an extract cannot read emission).
        set(_gs_variant_arg "-DEMISSION_EXTRACT=1")
        set(_gs_comment "Generating ${RETROPP_SHADER_FORMAT} EMISSION_EXTRACT shader header for ${_gs_STEM}")
    endif()
    # HISTORY rides with a fullscreen variant (the main variant, EMISSION, EMISSION_EXTRACT, BATCHED or GATHER) of
    # a `// @retropp:history` stage: it compiles with the history binding (HistoryTexture + HistoryCoverage
    # after the row-data store, and sampleHistory) and, except for the extract, writes the retained value and
    # its coverage as its second and third color targets. HISTORY_BODY marks a shader that defines
    # `float4 history(float2 uv)`, whose value is retained in place of the stage's own output; ADDITIVE marks
    # a history stage that also declares `// @retropp:additive`. HISTORY_CONSUMER rides with the SPRITE,
    # SPRITE_BELOW and EMISSION_RECT variants of a history stage, which bind the sprite-history store and define
    # sampleHistory() beside the body; ADDITIVE rides with those too, and HISTORY_BODY and ADDITIVE with
    # HISTORY_RECT and HISTORY_RECT_BELOW.
    # See gen_shader.cmake's HISTORY and HISTORY_CONSUMER blocks.
    if(_gs_HISTORY)
        list(APPEND _gs_variant_arg "-DHISTORY=1")
    endif()
    if(_gs_HISTORY_BODY)
        list(APPEND _gs_variant_arg "-DHISTORY_BODY=1")
    endif()
    if(_gs_ADDITIVE)
        list(APPEND _gs_variant_arg "-DADDITIVE=1")
    endif()
    if(_gs_HISTORY_CONSUMER)
        list(APPEND _gs_variant_arg "-DHISTORY_CONSUMER=1")
    endif()
    add_custom_command(
        OUTPUT "${_gs_OUT}"
        COMMAND "${CMAKE_COMMAND}"
                -DFORMAT=${RETROPP_SHADER_FORMAT} -DSTAGE=${_stage} -DSTEM=${_gs_STEM}
                "-DSRC=${_gs_SRC}"
                "-DOUT=${_gs_OUT}"
                "-DTMP=${CMAKE_CURRENT_BINARY_DIR}/generated-shaders/tmp"
                "-DINCLUDE=${RETROPP_SHADER_INCLUDE_DIR}"
                ${_gs_preamble_arg}
                ${_gs_variant_arg}
                ${RETROPP_SHADER_TOOL_ARGS}
                -P "${RETROPP_ENGINE_SOURCE_DIR}/shaders/gen_shader.cmake"
        DEPENDS "${_gs_SRC}"
                ${_gs_preamble_dep}
                ${_gs_variant_dep}
                ${RETROPP_SHADER_INCLUDES}
                "${RETROPP_ENGINE_SOURCE_DIR}/shaders/gen_shader.cmake"
        COMMENT "${_gs_comment}"
        VERBATIM)
    if(_gs_HEADERS_VAR)
        list(APPEND ${_gs_HEADERS_VAR} "${_gs_OUT}")
        set(${_gs_HEADERS_VAR} "${${_gs_HEADERS_VAR}}" PARENT_SCOPE)
    endif()
endfunction()

# Anchor a generated registry TU so a static library keeps it through the link. Every scan below
# (shaders, assets, routines) calls this on the TU it emits; a new registry added here calls it too.
#
# A registry TU's entire content is an anonymous-namespace static initializer, so it defines no symbol any
# other translation unit references. An executable links its own objects unconditionally and runs the
# initializer. A static library does not: an archive member is pulled into a link only to satisfy an
# undefined symbol, so an unanchored registry is discarded along with every registration it holds, and the
# baked bytes stay in the archive rather than reaching the program. The lookups then miss and fall back to
# a runtime disk read — which succeeds wherever the source tree is present and fails in a shipped artifact.
#
# The anchor is one extern "C" symbol defined in the TU plus an INTERFACE link option naming it undefined,
# so each consumer's link pulls in exactly that member. Whole-archive linkage would also work and is not
# used: it drags in every unrelated object of the consumer's library, against the lean-binary rule the
# registries are built around (routine_registry.h). Executables and shared libraries need no anchor and
# get none.
function(retropp_anchor_registry _target _registry _kind)
    get_target_property(_type ${_target} TYPE)
    if(NOT _type STREQUAL "STATIC_LIBRARY")
        return()
    endif()
    # A target name may carry characters a C identifier cannot (kirpich-lib); the symbol is per target AND
    # per registry kind, since one target can carry all three.
    string(MAKE_C_IDENTIFIER "${_target}" _ident)
    set(_sym "retropp_registry_anchor_${_kind}_${_ident}")
    file(APPEND "${_registry}"
        "// Linker anchor (retropp_anchor_registry). The initializer above defines no symbol anything\n"
        "// references, which is exactly what a static archive prunes. This gives the linker a reason to\n"
        "// keep this member; the matching -u / -INCLUDE link option is on the library's INTERFACE.\n"
        "extern \"C\" void ${_sym}() {}\n")
    # Mach-O decorates C symbols with a leading underscore; ELF and 64-bit COFF do not. SHELL: keeps the
    # two-token form intact through CMake's option handling.
    if(MSVC)
        target_link_options(${_target} INTERFACE "/INCLUDE:${_sym}")
    elseif(APPLE)
        target_link_options(${_target} INTERFACE "SHELL:-u _${_sym}")
    else()
        target_link_options(${_target} INTERFACE "SHELL:-u ${_sym}")
    endif()
endfunction()

# Auto-compile every custom shader a target REGISTERS BY PATH. A game writes only the
# .hlsl path in a registration call — `renderer.registerPostProcessStage("game/shaders/foo.frag.hlsl")`
# — and NO build rule: this scans the target's sources for registerPostProcessStage(...) CALLS, takes
# each call's .hlsl path, compiles it to this platform's GPU bytecode (retropp_generate_shader), and
# emits a generated registry TU whose static initializers register each path → its compiled
# ShaderVariants (retropp::detail::registerShaderVariants). The bytecode is embedded in the executable;
# the path the code passed resolves against it at runtime. Apply once per consumer target — there is no
# per-shader step. Re-run CMake after adding a NEW registration (the scan is a configure-time read).
#
# Call-keyed, exactly like the asset/routine scans (loadAtlas( / registerAudio …): the path is taken
# from a registration CALL, NOT from any bare "*.hlsl" literal in the source. A diagnostic string, a
# doc-example string, or any other stray path is therefore never compiled (and never fed to the cbuffer
# reflection, which FATAL_ERRORs on a path that doesn't resolve). Comments are stripped first (a path in
# a comment is never a registration); this is the call-keying layered on top of that.
#
# ${ARGN} = extra .hlsl paths to compile for this target that have NO registration call to discover —
# e.g. a device-free test that drives a shader's generated packer directly, with no Renderer to register
# through. Trusted, build-author-declared; not scanned.
function(retropp_autocompile_shaders _target)
    get_target_property(_srcs ${_target} SOURCES)
    set(_paths "")
    foreach(_extra ${ARGN})
        list(APPEND _paths "${_extra}")
    endforeach()
    foreach(_src ${_srcs})
        if(NOT IS_ABSOLUTE "${_src}")
            set(_src "${CMAKE_CURRENT_SOURCE_DIR}/${_src}")
        endif()
        if(EXISTS "${_src}")
            file(READ "${_src}" _text)
            # Strip comments BEFORE matching. A path written in a comment — an example, a doc note, a
            # disabled call — is NOT a real registration and must never be compiled. Block comments
            # first, then line comments.
            string(REGEX REPLACE "/\\*[^*]*\\*+([^/*][^*]*\\*+)*/" "" _text "${_text}")
            string(REGEX REPLACE "//[^\n]*" "" _text "${_text}")
            # Match each registerPostProcessStage(...) CALL up to its statement `;`, then take the .hlsl
            # path literal from inside it. `[^;(]*` between the name and `(` admits both the plain
            # `registerPostProcessStage(` and the templated `registerPostProcessStage<T>(` forms (the
            # `<T>` sits between the name and the paren). NOT keyed on bare "*.hlsl" literals.
            string(REGEX MATCHALL "registerPostProcessStage[^;(]*\\([^;]*;" _calls "${_text}")
            foreach(_call ${_calls})
                string(REGEX MATCH "\"[^\"]*\\.hlsl\"" _hit "${_call}")   # path = the call's .hlsl literal
                if(_hit)
                    string(REGEX REPLACE "\"" "" _p "${_hit}")
                    list(APPEND _paths "${_p}")
                endif()
            endforeach()
        endif()
    endforeach()
    list(REMOVE_DUPLICATES _paths)
    if(NOT _paths)
        return()
    endif()

    set(_gen_dir "${CMAKE_CURRENT_BINARY_DIR}/autoshaders/${_target}")
    set(_headers "")
    set(_reg_includes "")
    set(_reg_body "")
    foreach(_p ${_paths})
        get_filename_component(_fname "${_p}" NAME)            # foo.frag.hlsl
        string(REGEX REPLACE "\\.hlsl$" "" _stem "${_fname}")   # foo.frag
        string(REPLACE "." "_" _ns "${_stem}")                 # foo_frag
        if(IS_ABSOLUTE "${_p}")
            set(_abs "${_p}")
        else()
            set(_abs "${CMAKE_CURRENT_SOURCE_DIR}/${_p}")
        endif()
        # Feed the global custom-shader set that gen_effect_fields.cmake reflects into ScreenSpaceEffect's
        # param union. One union, shared by the engine lib + every consumer → ODR-safe. The batched variant
        # (below) reflects the SAME cbuffer, so it is NOT added here (its packer is the normal one).
        set_property(GLOBAL APPEND PROPERTY RETROPP_CUSTOM_SHADERS "${_abs}")
        # Read the RAW source once, up front: the `// @retropp:` declarations are COMMENTS, and the call
        # scan above stripped comments, so they must be read from the raw text. Emission is detected here
        # rather than beside the other opt-ins because the MAIN <ns> variant is itself the emission-bound
        # one (compiled with the emission binding), so its flag must be known before that variant is emitted.
        file(READ "${_abs}" _raw)
        set(_is_emission FALSE)
        set(_emission_kw "")
        set(_emission_consumer_lit "false")
        if(_raw MATCHES "//[ \t]*@retropp:[ \t]*emission")
            set(_is_emission TRUE)
            set(_emission_kw EMISSION)
            set(_emission_consumer_lit "true")
        endif()
        set(_is_additive FALSE)
        if(_raw MATCHES "//[ \t]*@retropp:[ \t]*additive")
            set(_is_additive TRUE)
        endif()
        # History is read here from the raw source, beside emission: every fullscreen variant of a
        # `// @retropp:history` stage carries the history binding. `_history_kw` is HISTORY, plus HISTORY_BODY when
        # the comment-stripped source defines a `float4 history(float2 uv)` body (a comment may contain the word
        # "history") and ADDITIVE when the stage also declares `// @retropp:additive`; it rides with the main,
        # batched, gather and emission-extract variants. `_history_consumer_kw` is HISTORY_CONSUMER, plus ADDITIVE
        # on an additive stage, riding with the sprite, sprite-below and emission-rect variants. Both are empty for
        # every other stage.
        set(_is_history FALSE)
        set(_history_kw "")
        set(_history_consumer_kw "")
        set(_history_consumer_lit "false")
        if(_raw MATCHES "//[ \t]*@retropp:[ \t]*history")
            set(_is_history TRUE)
            set(_history_kw HISTORY)
            set(_history_consumer_kw HISTORY_CONSUMER)
            set(_history_consumer_lit "true")
            string(REGEX REPLACE "//[^\n]*" "" _hicheck "${_raw}")
            if(_hicheck MATCHES "float4[ \t\r\n]+history[ \t\r\n]*\\(")
                list(APPEND _history_kw HISTORY_BODY)
            endif()
            if(_is_additive)
                list(APPEND _history_kw ADDITIVE)
                list(APPEND _history_consumer_kw ADDITIVE)
            endif()
        endif()
        # @retropp:emission + @retropp:additive is a contradiction: an emission consumer wants its own
        # extracted + blurred scratch retained for its pass; an additive stage batches a source-independent
        # delta into ONE pass with no retained scratch. Different contracts — one shader cannot be both.
        if(_is_emission AND _is_additive)
            message(FATAL_ERROR
                "gen_shader: ${_p} declares BOTH // @retropp:emission and // @retropp:additive — these are "
                "mutually exclusive contracts (an emission consumer retains a blurred scratch to sample; an "
                "additive stage batches a source-independent delta into one pass). Remove one declaration.")
        endif()
        # The MAIN fullscreen variant. For an emission-declared stage `${_emission_kw}` is EMISSION, so it
        # compiles with the emission binding (sampleEmission + EmissionTexture t1/s1, RowDataTexture → t2);
        # for every other stage it is empty and the variant is byte-identical to before.
        retropp_generate_shader(
            STEM ${_stem}
            SRC  "${_abs}"
            OUT  "${_gen_dir}/shaders/generated/${_ns}.h"
            PREAMBLE "${RETROPP_ENGINE_SOURCE_DIR}/shaders/include/retropp_effect.hlsli"
            ${_emission_kw}
            ${_history_kw}
            HEADERS_VAR _headers)
        string(APPEND _reg_includes "#include \"shaders/generated/${_ns}.h\"\n")
        # Additive opt-in: a `// @retropp:additive` declaration earns a SECOND compiled variant, the
        # instanced-additive region batch (<ns>_batched, the batched entry point). The renderer routes
        # eligible same-shader regions through it; undeclared shaders are unchanged (batched = null).
        set(_batched_ptr "nullptr")
        if(_is_additive)
            retropp_generate_shader(
                STEM ${_stem}
                SRC  "${_abs}"
                OUT  "${_gen_dir}/shaders/generated/${_ns}_batched.h"
                PREAMBLE "${RETROPP_ENGINE_SOURCE_DIR}/shaders/include/retropp_effect.hlsli"
                BATCHED
                ${_history_kw}
                HEADERS_VAR _headers)
            string(APPEND _reg_includes "#include \"shaders/generated/${_ns}_batched.h\"\n")
            set(_batched_ptr "&retropp::shaders::${_ns}_batched")
        endif()
        # Gather opt-OUT: gather routing is AUTOMATIC (a custom stage can only see sampleSource + its own
        # params, so gathering N replace regions into one union-shape pass is always safe). So EVERY custom
        # shader earns a gather variant (<ns>_gather, the gather entry point) EXCEPT (a) additive-declared
        # shaders — those belong to the additive path, and gather-once would silently turn their overlapping-glow SUMS
        # into a single application — and (b) `// @retropp:no-gather` shaders that genuinely want sequential
        # lap compounding. The registry absence IS the exclusion (no variant ⇒ no pipeline ⇒ unroutable);
        # the declarations are COMMENTS, read from the RAW source (the call scan above strips comments).
        # (c) `// @retropp:emission` shaders — an emission consumer has no gather variant either: gathered
        # regions with differing `.radius`/`.threshold` cannot share one blurred scratch (the same reason
        # additive is excluded); a region-confined emission custom runs on the per-region path instead.
        set(_gather_ptr "nullptr")
        if(NOT _is_additive AND NOT _is_emission AND NOT _raw MATCHES "//[ \t]*@retropp:[ \t]*no-gather")
            retropp_generate_shader(
                STEM ${_stem}
                SRC  "${_abs}"
                OUT  "${_gen_dir}/shaders/generated/${_ns}_gather.h"
                PREAMBLE "${RETROPP_ENGINE_SOURCE_DIR}/shaders/include/retropp_effect.hlsli"
                GATHER
                ${_history_kw}
                HEADERS_VAR _headers)
            string(APPEND _reg_includes "#include \"shaders/generated/${_ns}_gather.h\"\n")
            set(_gather_ptr "&retropp::shaders::${_ns}_gather")
        endif()
        # Sprite opt-OUT: a custom shader also runs INLINE on a sprite (Layer-scope, one pass) via a
        # <ns>_sprite variant — the sprite fragment with this body injected + sampleSource() reading the
        # sprite's own art — EXCEPT (a) // @retropp:no-sprite shaders and (b) shaders whose cbuffer carries an
        # int / uint param (the sprite-effect store is a float texture; only float params round-trip bit-exact).
        # The registry absence IS the exclusion (no variant ⇒ no pipeline ⇒ the sprite can't carry that custom
        # effect; the shader's Layer / Below use is unaffected).
        set(_sprite_ptr "nullptr")
        set(_sprite_ok TRUE)
        if(_raw MATCHES "//[ \t]*@retropp:[ \t]*no-sprite")
            set(_sprite_ok FALSE)
        endif()
        if(_sprite_ok)
            string(REGEX REPLACE "//[^\n]*" "" _nocomment "${_raw}")
            if(_nocomment MATCHES "cbuffer[^{]*{([^}]*)}")
                set(_cbcheck "${CMAKE_MATCH_1}")
                if(_cbcheck MATCHES "(^|[ \t\r\n;])(int|uint)[ \t\r\n]")
                    set(_sprite_ok FALSE)
                endif()
            endif()
        endif()
        set(_sprite_below_ptr "nullptr")
        set(_history_rect_ptr "nullptr")
        set(_history_rect_below_ptr "nullptr")
        if(_sprite_ok)
            # An emission-consumer stage's sprite variants get sampleEmission() (EMISSION_CONSUMER): the Layer
            # variant carries a stub (its field read is wired at the Layer-scope surface), the below variant
            # reads its blurred field for real. A non-consumer's variants are byte-identical to before.
            set(_sb_emission_kw "")
            if(_is_emission)
                set(_sb_emission_kw EMISSION_CONSUMER)
            endif()
            retropp_generate_shader(
                STEM ${_stem}
                SRC  "${_abs}"
                OUT  "${_gen_dir}/shaders/generated/${_ns}_sprite.h"
                SPRITE
                ${_sb_emission_kw}
                ${_history_consumer_kw}
                HEADERS_VAR _headers)
            string(APPEND _reg_includes "#include \"shaders/generated/${_ns}_sprite.h\"\n")
            set(_sprite_ptr "&retropp::shaders::${_ns}_sprite")
            # Below-custom variant: the SAME body inlined into the BELOW sprite fragment (sampleSource reads the
            # SCENE, not the art) so the shader can distort / grade the scene through a sprite silhouette (a
            # Below-scope Custom effect). Same eligibility as the Layer-scope sprite variant (a shader that
            # opts out of the sprite path opts out of both scopes); the registry absence IS the "no below-custom
            # variant" flag (the below sprite skips a Custom effect it can't run). `_sb_emission_kw` (set above)
            # gives an emission-consumer below variant sampleEmission() reading its blurred field for real.
            retropp_generate_shader(
                STEM ${_stem}
                SRC  "${_abs}"
                OUT  "${_gen_dir}/shaders/generated/${_ns}_sprite_below.h"
                SPRITE_BELOW
                ${_sb_emission_kw}
                ${_history_consumer_kw}
                HEADERS_VAR _headers)
            string(APPEND _reg_includes "#include \"shaders/generated/${_ns}_sprite_below.h\"\n")
            set(_sprite_below_ptr "&retropp::shaders::${_ns}_sprite_below")
            # A history stage on a sprite keeps its retained value in the sprite-history store, written by a fill
            # pass per scope: <ns>_history_rect (the body reading the sprite's art) and <ns>_history_rect_below (the
            # body reading the scene beneath a lens). `_history_rect_kw` carries the body and additive marks the
            # fullscreen variants carry, and the emission keyword the sprite variants carry.
            if(_is_history)
                set(_history_rect_kw ${_sb_emission_kw})
                if(_history_kw MATCHES "HISTORY_BODY")
                    list(APPEND _history_rect_kw HISTORY_BODY)
                endif()
                if(_is_additive)
                    list(APPEND _history_rect_kw ADDITIVE)
                endif()
                retropp_generate_shader(
                    STEM ${_stem}
                    SRC  "${_abs}"
                    OUT  "${_gen_dir}/shaders/generated/${_ns}_history_rect.h"
                    HISTORY_RECT
                    ${_history_rect_kw}
                    HEADERS_VAR _headers)
                string(APPEND _reg_includes "#include \"shaders/generated/${_ns}_history_rect.h\"\n")
                set(_history_rect_ptr "&retropp::shaders::${_ns}_history_rect")
                retropp_generate_shader(
                    STEM ${_stem}
                    SRC  "${_abs}"
                    OUT  "${_gen_dir}/shaders/generated/${_ns}_history_rect_below.h"
                    HISTORY_RECT_BELOW
                    ${_history_rect_kw}
                    HEADERS_VAR _headers)
                string(APPEND _reg_includes "#include \"shaders/generated/${_ns}_history_rect_below.h\"\n")
                set(_history_rect_below_ptr "&retropp::shaders::${_ns}_history_rect_below")
            endif()
        endif()
        # Emission WRITE half: an emission-declared shader that ALSO defines a `float4 emission(float2 uv)`
        # body (detected on the comment-stripped source — a comment may contain the word "emission") earns
        # the <ns>_emission EXTRACT variant, its emission() body run in the extract pass to AUTHOR the field
        # content. Absent the body the demand defaults to the stock brightpass at the effect's threshold, so
        # a cheap consumer stays one declaration line (emission variant = null).
        set(_emission_extract_ptr "nullptr")
        set(_emission_rect_ptr "nullptr")
        if(_is_emission)
            string(REGEX REPLACE "//[^\n]*" "" _emcheck "${_raw}")
            if(_emcheck MATCHES "float4[ \t\r\n]+emission[ \t\r\n]*\\(")
                retropp_generate_shader(
                    STEM ${_stem}
                    SRC  "${_abs}"
                    OUT  "${_gen_dir}/shaders/generated/${_ns}_emission.h"
                    PREAMBLE "${RETROPP_ENGINE_SOURCE_DIR}/shaders/include/retropp_effect.hlsli"
                    EMISSION_EXTRACT
                    ${_history_kw}
                    HEADERS_VAR _headers)
                string(APPEND _reg_includes "#include \"shaders/generated/${_ns}_emission.h\"\n")
                set(_emission_extract_ptr "&retropp::shaders::${_ns}_emission")
                # The below WRITE variant: the SAME emission() body over the rect-instanced below extract
                # fragment, so a Below-scope Custom lens's field is scene-authored just like the frame-class one.
                retropp_generate_shader(
                    STEM ${_stem}
                    SRC  "${_abs}"
                    OUT  "${_gen_dir}/shaders/generated/${_ns}_emission_rect.h"
                    EMISSION_RECT
                    ${_history_consumer_kw}
                    HEADERS_VAR _headers)
                string(APPEND _reg_includes "#include \"shaders/generated/${_ns}_emission_rect.h\"\n")
                set(_emission_rect_ptr "&retropp::shaders::${_ns}_emission_rect")
            endif()
        endif()
        # Register path → (compiled variants, generated cbuffer packer, batched, gather, sprite, sprite_below,
        # emission-extract, emission-rect | nullptr each; then the emissionConsumer and historyConsumer flags; then
        # history-rect and history-rect-below | nullptr each). The
        # packer is pack_<ns> from the shared custom_effect_packers.h (one inline fn per custom shader); every extra
        # variant reuses it (each rewrites the SAME cbuffer, so the packed bytes match).
        string(APPEND _reg_body
            "    retropp::detail::registerShaderVariants(\"${_p}\", &retropp::shaders::${_ns}, &retropp::shaders::pack_${_ns}, ${_batched_ptr}, ${_gather_ptr}, ${_sprite_ptr}, ${_sprite_below_ptr}, ${_emission_extract_ptr}, ${_emission_rect_ptr}, ${_emission_consumer_lit}, ${_history_consumer_lit}, ${_history_rect_ptr}, ${_history_rect_below_ptr});\n")
    endforeach()

    # The registry TU: its anonymous-namespace static initializer registers every scanned path → its
    # compiled ShaderVariants + packer before main(). Generated at configure time; recompiled when the
    # headers (build artifacts) change.
    set(_registry "${_gen_dir}/_retropp_shader_registry.cpp")
    file(WRITE "${_registry}"
        "// AUTO-GENERATED by retropp_autocompile_shaders for target '${_target}'. DO NOT EDIT.\n"
        "#include \"retropp/shader_registry.h\"\n"
        "#include \"retropp/generated/custom_effect_packers.h\"\n"
        "${_reg_includes}"
        "namespace {\n"
        "const bool _retropp_shaders_registered = [] {\n"
        "${_reg_body}"
        "    return true;\n"
        "}();\n"
        "}  // namespace\n")
    retropp_anchor_registry(${_target} "${_registry}" shaders)

    target_sources(${_target} PRIVATE "${_registry}")
    target_include_directories(${_target} PRIVATE "${_gen_dir}")
    add_custom_target(${_target}-autoshaders DEPENDS ${_headers})
    add_dependencies(${_target} ${_target}-autoshaders)
endfunction()

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/RetroppProgramVersion.cmake")
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/RetroppAlternateIcons.cmake")

# _retropp_program_icon_file(<target> <keyword> <path> <out_var> [ICNS]): the absolute path of the icon file a
# program declares as <keyword> <path>, relative to the calling directory or absolute. The configure stops for a file
# that is missing and for one that is not a PNG of 1024 × 1024 pixels — with ICNS, a file that is neither that nor an
# ICNS file — reading the PNG's size from its first 24 bytes, and a changed file reconfigures.
function(_retropp_program_icon_file _target _keyword _given _out_var)
    cmake_parse_arguments(PARSE_ARGV 4 _icon "ICNS" "" "")
    get_filename_component(_path "${_given}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    if(NOT EXISTS "${_path}" OR IS_DIRECTORY "${_path}")
        message(FATAL_ERROR "retropp_add_program(${_target}): ${_keyword} ${_given} does not exist")
    endif()
    # The PNG signature, then the IHDR chunk: its length, its type, the width and the height, big-endian. An ICNS
    # file begins with its type, icns.
    file(READ "${_path}" _head HEX LIMIT 24)
    if(_icon_ICNS AND _head MATCHES "^69636e73")
        # An ICNS file; retropp-iconscale reads its renditions when the build scales it.
    elseif(_head MATCHES "^89504e470d0a1a0a0000000d49484452")
        string(SUBSTRING "${_head}" 32 8 _width)
        string(SUBSTRING "${_head}" 40 8 _height)
        math(EXPR _width "0x${_width}")
        math(EXPR _height "0x${_height}")
        if(NOT _width EQUAL 1024 OR NOT _height EQUAL 1024)
            message(FATAL_ERROR "retropp_add_program(${_target}): ${_keyword} must be a PNG of 1024 × 1024 pixels; "
                                "${_given} is ${_width} × ${_height}")
        endif()
    elseif(_icon_ICNS)
        message(FATAL_ERROR "retropp_add_program(${_target}): ${_keyword} must be a PNG of 1024 × 1024 pixels or an "
                            "ICNS file; ${_given} is neither")
    else()
        message(FATAL_ERROR "retropp_add_program(${_target}): ${_keyword} must be a PNG; ${_given} is not one")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_path}")
    set(${_out_var} "${_path}" PARENT_SCOPE)
endfunction()

# retropp_add_program(<target> PACKAGE <id> [LABEL <text>] [VERSION <version>] [ICON <png>] [APPLE_ICON <png|icns>]
#                     [ALTERNATE_ICONS <png>…] [APPLE_ALTERNATE_ICONS <png|icns>…] SOURCES <files…>): one declaration
# of a program, the same on every platform. On macOS, Windows and Linux it is add_executable(<target> <files…>) —
# linking the engine, the language standard and the warnings stay the caller's own lines. On Android
# the program is the shared library SDL's activity loads: the sources plus src/android_entry.c (whose SDL_main
# forwards to the game's main()), linked with an export list that keeps only the names SDL's activity
# resolves, so the linker drops everything else, stripped after the link, then packaged as
# build/android/<target>.apk with install-<target> and start-<target> beside it; the entry writes what the
# program prints to stdout and stderr to the system log, so the library links Android's log library. PACKAGE
# is the application id on Android (com.mystudio.mygame) and is required everywhere so the call reads the
# same on every platform; the target carries it as its RETROPP_ANDROID_PACKAGE property, which
# retropp_add_program_test reads. LABEL is the name the launcher shows and defaults to the target name.
# On iOS the program is an app bundle: the sources plus the entry object retropp-ios-entry (src/ios_entry.c, the
# link's entry point, which hands the process to UIKit through SDL and calls the game's main() once the app has
# launched), an Info.plist written from PACKAGE, LABEL and the version, the home-screen icon's renditions when the
# program declares an icon, and a signature — ad hoc for the Simulator, the team's development identity and profile
# for a device — with install-<target> and start-<target> beside it over devicectl or simctl
# (cmake/ios/RetroppIos.cmake). PACKAGE is the bundle identifier on iOS.
# VERSION is the program's version, one to four whole numbers separated by periods (major[.minor[.patch[.tweak]]]),
# and defaults to the calling project's PROJECT_VERSION; the configure stops when neither gives one. Major is 0 to
# 2099 and minor, patch and tweak are 0 to 99. retropp_program_version (cmake/RetroppProgramVersion.cmake) reads it
# into the target's RETROPP_VERSION (the version as given), RETROPP_VERSION_SHORT (major.minor.patch) and
# RETROPP_VERSION_CODE (major × 1000000 + minor × 10000 + patch × 100 + tweak, one whole number that grows with every
# later version) properties. On Android the APK's manifest carries the code as versionCode and the version as
# versionName; on iOS the bundle's Info.plist carries the short form as CFBundleShortVersionString and the code as
# CFBundleVersion.
# ICON is the program's icon: one square PNG of 1024 × 1024 pixels, a path relative to the calling directory or
# absolute; the configure stops for a file that is missing, is not a PNG or has another size, and a changed picture
# reconfigures. On Linux and Windows the build scales it to 256 pixels with retropp-iconscale (tools/iconscale) and
# bakes the rendition into the program, and the window and its taskbar button show it from the first frame
# (Window::icon); on macOS the build adds nothing, and a picture the game hands the window shows in the Dock while
# the program runs. On Android the build scales it into the APK's launcher icon at each screen density and into the
# foreground of its adaptive icon, over a black background. On iOS it is the home-screen icon when APPLE_ICON is
# absent. The target carries the absolute path as its RETROPP_ICON property.
# APPLE_ICON is the program's icon on Apple platforms: a PNG of 1024 × 1024 pixels or an ICNS file, a path relative
# to the calling directory or absolute; the configure stops, on every platform, for a file that is missing or is
# neither, and a changed file reconfigures. On iOS the build scales it — or ICON where APPLE_ICON is absent — with
# retropp-iconscale into the home-screen icon's four renditions, 120 and 180 pixels for iPhone and 152 and 167 for
# iPad, which sit at the bundle's root beside the executable and are named in the Info.plist's CFBundleIcons and
# CFBundleIcons~ipad; of an ICNS file it reads the largest rendition stored as a PNG. The target carries the
# absolute path as its RETROPP_APPLE_ICON property.
# ALTERNATE_ICONS names the program's built-in icons, the ones a game shows by name (Window::icon): each a square PNG
# of 1024 × 1024 pixels, a path relative to the calling directory or absolute, checked as ICON is. An icon's name is
# its file's name without the extension — art/night.png names night — and is lowercase letters, digits and
# underscores, beginning with a letter (retropp_alternate_icon_names, cmake/RetroppAlternateIcons.cmake); the
# configure stops for a name outside that rule, for two files with one name, and for ALTERNATE_ICONS without ICON,
# since a named icon is an alternative to the program's own. On macOS, Windows and Linux the build scales each to 256
# pixels with retropp-iconscale and bakes the renditions into the program. On Android each is a launcher icon at each
# screen density with an adaptive icon of its own, the launcher showing it through an activity alias of its name; the
# program's launcher entries then start an activity that starts the program's activity and finishes, so the game
# keeps running while its icon changes. On iOS the build scales each into four renditions beside the home-screen
# icon's, named in the Info.plist's CFBundleAlternateIcons. The target carries the names and files as its
# RETROPP_ALTERNATE_ICONS property, a list of <name>=<absolute path> in the order given.
# APPLE_ALTERNATE_ICONS are the program's built-in icons on Apple platforms: each a PNG of 1024 × 1024 pixels or an
# ICNS file, standing in for the ALTERNATE_ICONS file of its name, whose renditions iOS then reads from it. The
# configure stops, on every platform, for one whose name ALTERNATE_ICONS does not declare, so a game names one set of
# icons on every platform. The target carries them as its RETROPP_APPLE_ALTERNATE_ICONS property, a list of
# <name>=<absolute path>.
function(retropp_add_program _target)
    cmake_parse_arguments(PARSE_ARGV 1 _retropp_prog "" "PACKAGE;LABEL;VERSION;ICON;APPLE_ICON"
                          "SOURCES;ALTERNATE_ICONS;APPLE_ALTERNATE_ICONS")
    if(NOT _retropp_prog_PACKAGE)
        message(FATAL_ERROR "retropp_add_program(${_target}): PACKAGE <id> is required")
    endif()
    if(NOT _retropp_prog_SOURCES)
        message(FATAL_ERROR "retropp_add_program(${_target}): SOURCES <files…> is required")
    endif()
    if(NOT _retropp_prog_LABEL)
        set(_retropp_prog_LABEL "${_target}")
    endif()
    if("${_retropp_prog_VERSION}" STREQUAL "")
        set(_retropp_prog_VERSION "${PROJECT_VERSION}")
    endif()
    if("${_retropp_prog_VERSION}" STREQUAL "")
        message(FATAL_ERROR "retropp_add_program(${_target}): VERSION <major.minor[.patch[.tweak]]> is required; "
                            "the project declares no version")
    endif()
    retropp_program_version("${_retropp_prog_VERSION}" _retropp_prog_version_code _retropp_prog_version_short)
    if(_retropp_prog_ICON)
        _retropp_program_icon_file(${_target} ICON "${_retropp_prog_ICON}" _retropp_prog_icon)
    endif()
    if(_retropp_prog_APPLE_ICON)
        _retropp_program_icon_file(${_target} APPLE_ICON "${_retropp_prog_APPLE_ICON}" _retropp_prog_apple_icon ICNS)
    endif()
    # The named icons: <name>=<absolute path> for each, in the order given.
    set(_retropp_prog_alternates "")
    set(_retropp_prog_apple_alternates "")
    if(_retropp_prog_ALTERNATE_ICONS)
        if(NOT _retropp_prog_ICON)
            message(FATAL_ERROR "retropp_add_program(${_target}): ALTERNATE_ICONS needs ICON; a named icon is an "
                                "alternative to the program's own")
        endif()
        retropp_alternate_icon_names(${_target} ALTERNATE_ICONS _retropp_prog_alternate_names
                                     ${_retropp_prog_ALTERNATE_ICONS})
        foreach(_given _name IN ZIP_LISTS _retropp_prog_ALTERNATE_ICONS _retropp_prog_alternate_names)
            _retropp_program_icon_file(${_target} ALTERNATE_ICONS "${_given}" _path)
            list(APPEND _retropp_prog_alternates "${_name}=${_path}")
        endforeach()
    endif()
    if(_retropp_prog_APPLE_ALTERNATE_ICONS)
        retropp_alternate_icon_names(${_target} APPLE_ALTERNATE_ICONS _retropp_prog_apple_names
                                     ${_retropp_prog_APPLE_ALTERNATE_ICONS})
        foreach(_given _name IN ZIP_LISTS _retropp_prog_APPLE_ALTERNATE_ICONS _retropp_prog_apple_names)
            if(NOT _name IN_LIST _retropp_prog_alternate_names)
                message(FATAL_ERROR "retropp_add_program(${_target}): APPLE_ALTERNATE_ICONS ${_given} names ${_name}, "
                                    "which ALTERNATE_ICONS does not declare; an Apple alternate icon stands in for the "
                                    "icon of its name")
            endif()
            _retropp_program_icon_file(${_target} APPLE_ALTERNATE_ICONS "${_given}" _path ICNS)
            list(APPEND _retropp_prog_apple_alternates "${_name}=${_path}")
        endforeach()
    endif()
    if(ANDROID)
        add_library(${_target} SHARED ${_retropp_prog_SOURCES} $<TARGET_OBJECTS:retropp-android-entry>)
        target_compile_options(${_target} PRIVATE $<$<CONFIG:Release>:-g0>)
        target_link_options(${_target} PRIVATE
            "-Wl,--version-script=${RETROPP_ENGINE_SOURCE_DIR}/cmake/android/exports.map")
        target_link_libraries(${_target} PRIVATE log)
        add_custom_command(TARGET ${_target} POST_BUILD
            COMMAND "${CMAKE_STRIP}" --strip-unneeded "$<TARGET_FILE:${_target}>"
            COMMENT "Stripping ${_target}"
            VERBATIM)
    elseif(IOS)
        add_executable(${_target} MACOSX_BUNDLE ${_retropp_prog_SOURCES} $<TARGET_OBJECTS:retropp-ios-entry>)
        target_link_options(${_target} PRIVATE "-Wl,-e,_retropp_ios_entry")
    else()
        add_executable(${_target} ${_retropp_prog_SOURCES})
        set(_retropp_prog_bake_own OFF)
        if(_retropp_prog_ICON AND (WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux"))
            set(_retropp_prog_bake_own ON)
        endif()
        if(_retropp_prog_bake_own OR _retropp_prog_alternates)
            # The 256-pixel renditions — the program's own icon on Linux and Windows, the named icons on every desktop
            # — then the file that registers their bytes before main() (cmake/RetroppIconTu.cmake).
            retropp_iconscale(_retropp_prog_scale _retropp_prog_scale_dep)
            set(_retropp_prog_gen "${CMAKE_CURRENT_BINARY_DIR}/programicon/${_target}")
            file(MAKE_DIRECTORY "${_retropp_prog_gen}")
            string(MAKE_C_IDENTIFIER "${_target}" _retropp_prog_ident)
            set(_retropp_prog_tu_png "")
            set(_retropp_prog_tu_deps "")
            if(_retropp_prog_bake_own)
                add_custom_command(OUTPUT "${_retropp_prog_gen}/icon_256.png"
                    COMMAND ${_retropp_prog_scale} "${_retropp_prog_icon}" 256 "${_retropp_prog_gen}/icon_256.png"
                    DEPENDS "${_retropp_prog_icon}" ${_retropp_prog_scale_dep}
                    COMMENT "Scaling ${_target}'s icon to 256 pixels"
                    VERBATIM)
                set(_retropp_prog_tu_png "${_retropp_prog_gen}/icon_256.png")
                list(APPEND _retropp_prog_tu_deps "${_retropp_prog_tu_png}")
            endif()
            set(_retropp_prog_tu_alternates "")
            foreach(_entry IN LISTS _retropp_prog_alternates)
                string(REGEX REPLACE "=.*$" "" _name "${_entry}")
                string(REGEX REPLACE "^[^=]*=" "" _path "${_entry}")
                set(_rendition "${_retropp_prog_gen}/icon_${_name}_256.png")
                add_custom_command(OUTPUT "${_rendition}"
                    COMMAND ${_retropp_prog_scale} "${_path}" 256 "${_rendition}"
                    DEPENDS "${_path}" ${_retropp_prog_scale_dep}
                    COMMENT "Scaling ${_target}'s icon ${_name} to 256 pixels"
                    VERBATIM)
                list(APPEND _retropp_prog_tu_alternates "${_name}=${_rendition}")
                list(APPEND _retropp_prog_tu_deps "${_rendition}")
            endforeach()
            add_custom_command(OUTPUT "${_retropp_prog_gen}/_retropp_program_icon.cpp"
                COMMAND "${CMAKE_COMMAND}" "-DPNG=${_retropp_prog_tu_png}" "-DALTERNATES=${_retropp_prog_tu_alternates}"
                        "-DOUT=${_retropp_prog_gen}/_retropp_program_icon.cpp" "-DIDENT=${_retropp_prog_ident}"
                        -P "${RETROPP_ENGINE_SOURCE_DIR}/cmake/RetroppIconTu.cmake"
                DEPENDS ${_retropp_prog_tu_deps} "${RETROPP_ENGINE_SOURCE_DIR}/cmake/RetroppIconTu.cmake"
                COMMENT "Baking ${_target}'s icons"
                VERBATIM)
            target_sources(${_target} PRIVATE "${_retropp_prog_gen}/_retropp_program_icon.cpp")
        endif()
    endif()
    set_target_properties(${_target} PROPERTIES
        RETROPP_ANDROID_PACKAGE "${_retropp_prog_PACKAGE}"
        RETROPP_VERSION         "${_retropp_prog_VERSION}"
        RETROPP_VERSION_SHORT   "${_retropp_prog_version_short}"
        RETROPP_VERSION_CODE    "${_retropp_prog_version_code}")
    if(_retropp_prog_ICON)
        set_property(TARGET ${_target} PROPERTY RETROPP_ICON "${_retropp_prog_icon}")
    endif()
    if(_retropp_prog_APPLE_ICON)
        set_property(TARGET ${_target} PROPERTY RETROPP_APPLE_ICON "${_retropp_prog_apple_icon}")
    endif()
    if(_retropp_prog_alternates)
        set_property(TARGET ${_target} PROPERTY RETROPP_ALTERNATE_ICONS "${_retropp_prog_alternates}")
    endif()
    if(_retropp_prog_apple_alternates)
        set_property(TARGET ${_target} PROPERTY RETROPP_APPLE_ALTERNATE_ICONS "${_retropp_prog_apple_alternates}")
    endif()
    # The APK and the app bundle read the version and the icon from the properties above.
    if(ANDROID)
        retropp_android_apk(${_target} PACKAGE "${_retropp_prog_PACKAGE}" LABEL "${_retropp_prog_LABEL}")
    elseif(IOS)
        retropp_ios_bundle(${_target} PACKAGE "${_retropp_prog_PACKAGE}" LABEL "${_retropp_prog_LABEL}")
    endif()
endfunction()

# retropp_add_program_test(NAME <name> TARGET <target> [ARGS <args…>] [FORWARD_ENV <names…>]): one ctest row
# that runs a program declared by retropp_add_program, the same line on every platform. On macOS, Windows and
# Linux it is add_test(NAME <name> COMMAND <target> <args…>): the program's executable with its arguments. On
# Android the row runs cmake/android/RunOnDevice.cmake, which installs build/android/<target>.apk on the
# connected device or emulator, starts it with the arguments, waits for main to return and exits with its
# status, so SKIP_RETURN_CODE and a pass or failure read as they do on the desktop; what the program prints
# is read from the system log, shown in the row's output and written to build/android/logs/<name>.log. A
# device runs one program at a time, so every such row runs serially and holds the android_device lock.
# FORWARD_ENV names environment variables that, when set where ctest runs, the program receives as
# --env NAME=VALUE arguments ahead of its own, since a program on the device has no environment of the
# build machine's; it is read on Android only. On iOS no row registers: ctest on the build machine runs what the
# build machine can run, and a program built for iOS runs on a device or the Simulator through install-<target>
# and start-<target>.
function(retropp_add_program_test)
    cmake_parse_arguments(PARSE_ARGV 0 _retropp_pt "" "NAME;TARGET" "ARGS;FORWARD_ENV")
    if(NOT _retropp_pt_NAME OR NOT _retropp_pt_TARGET)
        message(FATAL_ERROR "retropp_add_program_test: NAME <name> and TARGET <target> are required")
    endif()
    if(ANDROID)
        string(REPLACE ";" "\\;" _retropp_pt_args "${_retropp_pt_ARGS}")
        string(REPLACE ";" "\\;" _retropp_pt_env "${_retropp_pt_FORWARD_ENV}")
        add_test(NAME ${_retropp_pt_NAME}
                 COMMAND ${CMAKE_COMMAND}
                         -DADB=${RETROPP_ANDROID_ADB}
                         -DAPK=${CMAKE_BINARY_DIR}/android/${_retropp_pt_TARGET}.apk
                         -DPACKAGE=$<TARGET_PROPERTY:${_retropp_pt_TARGET},RETROPP_ANDROID_PACKAGE>
                         "-DARGS=${_retropp_pt_args}"
                         "-DFORWARD_ENV=${_retropp_pt_env}"
                         -DLOG=${CMAKE_BINARY_DIR}/android/logs/${_retropp_pt_NAME}.log
                         -P ${RETROPP_ENGINE_SOURCE_DIR}/cmake/android/RunOnDevice.cmake)
        set_tests_properties(${_retropp_pt_NAME} PROPERTIES RUN_SERIAL TRUE RESOURCE_LOCK android_device)
    elseif(IOS)
        # No row on iOS.
    else()
        add_test(NAME ${_retropp_pt_NAME} COMMAND ${_retropp_pt_TARGET} ${_retropp_pt_ARGS})
    endif()
endfunction()

# retropp_add_example(<name>): one line per in-tree example. Each new example lives in its OWN directory
# examples/<name>/ (ALL its .cpp + its own examples/<name>/assets/ for the committed art + generator) —
# self-contained, never loose under examples/. The example may be MULTI-FILE: every .cpp in the dir is
# compiled into retropp-<name>-demo (a CONFIGURE_DEPENDS glob, so adding/removing a TU re-globs on the
# next build). The asset / routine / shader scans iterate the target's full SOURCES, so loaders and
# register* calls are found in whichever TU they live in. Declares it as retropp-<name>-demo, links the
# engine, sets C++20 + warnings, applies the custom-shader autoscan, and gives it its OWN output dir
# (build/<name>_demo) so the shared retropp-demo-assets pile is NEVER copied beside it — only this
# example's own policy-driven assets ride along (placed there by the auto-finalizer's per-target copy,
# retropp_finalize_assets). The convention for NEW examples; existing flat demos keep the shared pile
# (retiring the shared pile is a separate cleanup).
# DIRECTORY names a grouping subdirectory when several examples for one system share a folder (e.g.
# snes/player); it defaults to the example's own name, so a flat example passes nothing. The build tree
# keeps the grouping: examples/snes/player builds into build/examples/snes/player_demo, and a flat
# example into build/examples/<name>_demo.
# ICON, APPLE_ICON, ALTERNATE_ICONS and APPLE_ALTERNATE_ICONS are retropp_add_program's, passed to it when given: the
# example's icon, a PNG of 1024 × 1024 pixels; its icon on Apple platforms, a PNG of 1024 × 1024 pixels or an ICNS
# file; its built-in icons, each a PNG of 1024 × 1024 pixels named after its file; and its built-in icons on Apple
# platforms, each a PNG of 1024 × 1024 pixels or an ICNS file. Every path is relative to the engine's source
# directory.
function(retropp_add_example _name)
    cmake_parse_arguments(PARSE_ARGV 1 _retropp_ex "" "DIRECTORY;ICON;APPLE_ICON"
                          "ALTERNATE_ICONS;APPLE_ALTERNATE_ICONS")
    if(NOT _retropp_ex_DIRECTORY)
        set(_retropp_ex_DIRECTORY "${_name}")
    endif()
    get_filename_component(_retropp_ex_group "${_retropp_ex_DIRECTORY}" DIRECTORY)
    get_filename_component(_retropp_ex_leaf "${_retropp_ex_DIRECTORY}" NAME)
    if(_retropp_ex_group)
        set(_retropp_ex_out "${CMAKE_BINARY_DIR}/examples/${_retropp_ex_group}/${_retropp_ex_leaf}_demo")
    else()
        set(_retropp_ex_out "${CMAKE_BINARY_DIR}/examples/${_name}_demo")
    endif()
    file(GLOB _retropp_ex_srcs CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/examples/${_retropp_ex_DIRECTORY}/*.cpp")
    set(_retropp_ex_icons "")
    if(_retropp_ex_ICON)
        list(APPEND _retropp_ex_icons ICON "${_retropp_ex_ICON}")
    endif()
    if(_retropp_ex_APPLE_ICON)
        list(APPEND _retropp_ex_icons APPLE_ICON "${_retropp_ex_APPLE_ICON}")
    endif()
    if(_retropp_ex_ALTERNATE_ICONS)
        list(APPEND _retropp_ex_icons ALTERNATE_ICONS ${_retropp_ex_ALTERNATE_ICONS})
    endif()
    if(_retropp_ex_APPLE_ALTERNATE_ICONS)
        list(APPEND _retropp_ex_icons APPLE_ALTERNATE_ICONS ${_retropp_ex_APPLE_ALTERNATE_ICONS})
    endif()
    retropp_add_program(retropp-${_name}-demo PACKAGE org.retropp.examples.${_name} LABEL "${_name}"
                        ${_retropp_ex_icons} SOURCES ${_retropp_ex_srcs})
    target_compile_features(retropp-${_name}-demo PRIVATE cxx_std_20)
    target_link_libraries(retropp-${_name}-demo PRIVATE retropp::engine)
    retropp_set_warnings(retropp-${_name}-demo)
    retropp_autocompile_shaders(retropp-${_name}-demo)
    set_target_properties(retropp-${_name}-demo PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${_retropp_ex_out}")
endfunction()

# Asset embed/copy — driven ENTIRELY by the code. The asset POLICY in a loadAtlas() /
# loadMapPng() / loadPaletteImage() / loadImage() / registerData() call is the single source of truth, and the build
# acts on it automatically, per asset:
#   * Embed        → the file's bytes are baked into the binary (a constexpr array + a pre-main()
#                    registerEmbeddedAsset) and decoded from memory at runtime.
#   * LoadFromPath → the file is COPIED to the build output beside the binary (at its logical path), so
#                    the runtime disk read (assetPath()) finds it.
# The developer writes NO build rule — not to embed, not to copy. This runs automatically on every
# engine-linking target (retropp_finalize_assets, below); a target whose code has no asset calls is a
# no-op. The code says embed-or-load; the build copies-or-bakes. That is the whole feature.
#
# Policy resolution mirrors retropp::resolveAssetPolicy exactly, at build time — two tiers:
#   per-call AssetPolicy:: token in the call  >  per-type default
#   (loadMapPng = Embed, loadPaletteImage = Embed, loadAtlas = LoadFromPath,
#    loadImage = LoadFromPath, registerData = LoadFromPath).
#
# Conservative by construction — the copyright hazard is baking a LoadFromPath asset, so this NEVER does:
#   * an asset is baked ONLY when its policy clearly resolves to Embed;
#   * a logical path whose file is absent at ${CMAKE_SOURCE_DIR}/<logical> is left alone (an Embed one
#     falls back to the runtime disk read; a LoadFromPath one is the consumer's to ship) — never
#     silently mis-resolved;
#   * comments are stripped before matching (a path in a comment is never touched), reusing the M.a scan
#     discipline; the matcher keys on `<loader>(` so loadAtlasFromMemory / loadMapPngFromMemory and the
#     "loadAtlas:"-style strings never match.
# Collect the driver images declared in `_text` (one source file, comments already stripped), appending
# each image's logical path to the Embed list or the Copy list by its OWN policy.
#
# A driver image is not shaped like the calls the loader scans read. `AudioLibrary::registerDriver` takes a
# DriverPathBinding, and that binding is normally its own variable declaration — so the registerDriver
# statement holds a variable name and no path at all. The paths live in the DriverImagePath initializers
# inside the binding, which is what this keys on. A binding also carries SEVERAL images, each with its own
# `.policy`, so a per-statement policy would get at least one of them wrong: a driver commonly pairs an
# Embed boot stub with a LoadFromPath image that must never be baked (copyright-derived content).
#
# An image whose `.policy` is unset resolves to Embed — `DriverImagePath::policy` is a
# std::optional<AssetPolicy> and AudioSystem resolves it against Embed at host() time, so the build and the
# runtime agree. As with every other scan the policy must be a literal `AssetPolicy::…` token to be seen.
function(retropp_scan_driver_images _text _out_embed _out_copy)
    set(_embed "${${_out_embed}}")
    set(_copy "${${_out_copy}}")
    string(REGEX MATCHALL "DriverImagePath[ \t\r\n]*\\{[^{}]*\\}" _images "${_text}")
    foreach(_image IN LISTS _images)
        string(REGEX MATCH "\\.path[ \t\r\n]*=[ \t\r\n]*\"([^\"]*)\"" _matched "${_image}")
        if(NOT _matched)
            continue()   # a path built at runtime is not scannable, exactly as elsewhere
        endif()
        set(_logical "${CMAKE_MATCH_1}")
        if(_image MATCHES "AssetPolicy::LoadFromPath")
            list(APPEND _copy "${_logical}")
        else()
            list(APPEND _embed "${_logical}")
        endif()
    endforeach()
    set(${_out_embed} "${_embed}" PARENT_SCOPE)
    set(${_out_copy} "${_copy}" PARENT_SCOPE)
endfunction()

# The instruction set each `.asm` driver image is written in, for the routine bake: set as
# `_isa_of_<the logical path as a C identifier>` in the caller's scope. An image's own `.isa` when it names
# one; otherwise the `.isa` of the HostedDriverBinding statement it is declared in — read with the images
# taken out, so an image's token never stands for the binding's; otherwise SM83, the binding's default. As
# with the policy, only a literal `Isa::…` token is seen.
function(retropp_scan_driver_image_isas _text)
    string(REGEX MATCHALL "HostedDriverBinding[^;]*;" _bindings "${_text}")
    foreach(_binding IN LISTS _bindings)
        string(REGEX REPLACE "DriverImagePath[ \t\r\n]*\\{[^{}]*\\}" "" _root "${_binding}")
        if(_root MATCHES "Isa::Wdc65816")
            set(_root_isa "Wdc65816")
        elseif(_root MATCHES "Isa::Spc700")
            set(_root_isa "Spc700")
        else()
            set(_root_isa "Sm83")
        endif()
        string(REGEX MATCHALL "DriverImagePath[ \t\r\n]*\\{[^{}]*\\}" _images "${_binding}")
        foreach(_image IN LISTS _images)
            string(REGEX MATCH "\\.path[ \t\r\n]*=[ \t\r\n]*\"([^\"]*)\"" _matched "${_image}")
            if(NOT _matched)
                continue()
            endif()
            set(_logical "${CMAKE_MATCH_1}")
            if(_image MATCHES "\\.isa[ \t\r\n]*=[ \t\r\n]*Isa::(Sm83|Wdc65816|Spc700)")
                set(_isa "${CMAKE_MATCH_1}")
            else()
                set(_isa "${_root_isa}")
            endif()
            string(MAKE_C_IDENTIFIER "${_logical}" _key)
            set(_isa_of_${_key} "${_isa}" PARENT_SCOPE)
        endforeach()
    endforeach()
endfunction()

function(retropp_autoembed_assets _target)
    get_target_property(_srcs ${_target} SOURCES)
    if(NOT _srcs)
        return()
    endif()

    # Scan every loader call → its logical path + resolved policy → the Embed set / the Copy set.
    set(_embed_paths "")
    set(_copy_paths "")
    foreach(_src ${_srcs})
        if(NOT IS_ABSOLUTE "${_src}")
            set(_src "${CMAKE_CURRENT_SOURCE_DIR}/${_src}")
        endif()
        if(NOT EXISTS "${_src}")
            continue()
        endif()
        file(READ "${_src}" _t)
        string(REGEX REPLACE "/\\*[^*]*\\*+([^/*][^*]*\\*+)*/" "" _t "${_t}")
        string(REGEX REPLACE "//[^\n]*" "" _t "${_t}")
        foreach(_loader loadMapPng loadAtlas loadImage loadPaletteImage registerAudio registerData)
            if(_loader STREQUAL "loadMapPng" OR _loader STREQUAL "loadPaletteImage")
                set(_type_default "Embed")  # bespoke build-time data (index grid / palette colors)
            else()
                # loadAtlas, loadImage, registerAudio PCM and registerData all ship beside the binary: each is a
                # family whose content a game may have no right to redistribute, so omitting the policy
                # must never bake.
                set(_type_default "LoadFromPath")
            endif()
            # Each call: the loader name immediately followed by `(`, up to the statement's first `;`.
            string(REGEX MATCHALL "${_loader}\\([^;]*;" _calls "${_t}")
            foreach(_call ${_calls})
                string(REGEX MATCH "\"[^\"]*\"" _pathlit "${_call}")   # path = first string literal
                if(NOT _pathlit)
                    continue()
                endif()
                string(REGEX REPLACE "\"" "" _logical "${_pathlit}")
                # registerAudio carries BOTH chiptune (.asm — the routine scan assembles those) and audio
                # files (.wav/.ogg/..., and a .brr sample in the SNES sound chip's format) — a file-bytes
                # asset baked/copied like a PNG, here. Skip its .asm calls so only the audio files are
                # handled on the asset side.
                if(_loader STREQUAL "registerAudio" AND
                   NOT _logical MATCHES "\\.(wav|ogg|flac|mp3|brr)$")
                    continue()
                endif()
                if(_call MATCHES "AssetPolicy::Embed")
                    set(_eff "Embed")
                elseif(_call MATCHES "AssetPolicy::LoadFromPath")
                    set(_eff "LoadFromPath")
                else()
                    set(_eff "${_type_default}")
                endif()
                if(_eff STREQUAL "Embed")
                    list(APPEND _embed_paths "${_logical}")
                else()
                    list(APPEND _copy_paths "${_logical}")
                endif()
            endforeach()
        endforeach()
        # Driver images (registerDriver): a non-`.asm` image is raw bytes, so it bakes and copies on this
        # side. The `.asm` ones belong to the routine scan, which assembles them first.
        set(_drv_embed "")
        set(_drv_copy "")
        retropp_scan_driver_images("${_t}" _drv_embed _drv_copy)
        foreach(_logical IN LISTS _drv_embed)
            if(NOT _logical MATCHES "\\.asm$")
                list(APPEND _embed_paths "${_logical}")
            endif()
        endforeach()
        foreach(_logical IN LISTS _drv_copy)
            if(NOT _logical MATCHES "\\.asm$")
                list(APPEND _copy_paths "${_logical}")
            endif()
        endforeach()
    endforeach()
    if(_embed_paths)
        list(REMOVE_DUPLICATES _embed_paths)
    endif()
    if(_copy_paths)
        list(REMOVE_DUPLICATES _copy_paths)
    endif()

    # ── LoadFromPath → copy the file beside the binary — on Android into the APK's assets tree, at the same
    # logical path — so the runtime read (assetPath(logical), rooted at the executable directory by default;
    # on Android the logical path itself) finds it. Only files that exist at the project-root logical path
    # are copied; anything else is the consumer's own to ship.
    if(ANDROID)
        set(_copy_root "${CMAKE_BINARY_DIR}/android/${_target}/assets")
    else()
        set(_copy_root "$<TARGET_FILE_DIR:${_target}>")
    endif()
    foreach(_logical ${_copy_paths})
        set(_abs "${CMAKE_SOURCE_DIR}/${_logical}")
        if(NOT EXISTS "${_abs}")
            continue()
        endif()
        get_filename_component(_dir "${_logical}" DIRECTORY)
        add_custom_command(TARGET ${_target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "${_copy_root}/${_dir}"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${_abs}" "${_copy_root}/${_logical}"
            COMMENT "Copying LoadFromPath asset '${_logical}' for ${_target}")
    endforeach()

    # ── Embed → bake the file's bytes into the binary.
    if(NOT _embed_paths)
        return()
    endif()
    set(_gen_dir "${CMAKE_CURRENT_BINARY_DIR}/autoassets/${_target}")
    file(MAKE_DIRECTORY "${_gen_dir}/generated")
    set(_reg_includes "")
    set(_reg_body "")
    set(_idx 0)
    # The baked arrays are namespace-scope inline constexpr variables, so their names are external and must
    # be unique across every target that reaches one link. Two targets in the same program — the documented
    # library-plus-executable layout is exactly that — otherwise both emit retropp_asset_0 and the linker
    # merges them, leaving one target's registry pointing at the other's bytes.
    string(MAKE_C_IDENTIFIER "${_target}" _ident)
    foreach(_logical ${_embed_paths})
        set(_abs "${CMAKE_SOURCE_DIR}/${_logical}")
        if(NOT EXISTS "${_abs}")
            message(STATUS "retropp_autoembed_assets(${_target}): Embed asset '${_logical}' not found at "
                           "'${_abs}' — skipped (falls back to the runtime disk read).")
            continue()
        endif()
        # Re-run configure if the asset's bytes change, so the baked copy stays current.
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_abs}")
        file(READ "${_abs}" _hex HEX)
        string(LENGTH "${_hex}" _hexlen)
        math(EXPR _nbytes "${_hexlen} / 2")
        string(REGEX REPLACE "(..)" "0x\\1," _bytes "${_hex}")
        set(_sym "retropp_asset_${_ident}_${_idx}")
        file(WRITE "${_gen_dir}/generated/asset_${_idx}.h"
            "// AUTO-GENERATED by retropp_autoembed_assets for '${_logical}'. DO NOT EDIT.\n"
            "#pragma once\n#include <cstddef>\n#include <cstdint>\n"
            "namespace retropp::generated {\n"
            "inline constexpr std::uint8_t ${_sym}[] = { ${_bytes} };\n"
            "inline constexpr std::size_t  ${_sym}_size = ${_nbytes};\n"
            "}  // namespace retropp::generated\n")
        string(APPEND _reg_includes "#include \"generated/asset_${_idx}.h\"\n")
        string(APPEND _reg_body
            "    retropp::detail::registerEmbeddedAsset(\"${_logical}\", "
            "retropp::generated::${_sym}, retropp::generated::${_sym}_size);\n")
        math(EXPR _idx "${_idx} + 1")
    endforeach()
    if(_idx EQUAL 0)
        return()
    endif()

    # The registry TU: its anonymous-namespace static initializer registers every baked path → its
    # bytes before main(), exactly like the shader registry TU.
    set(_registry "${_gen_dir}/_retropp_asset_registry.cpp")
    file(WRITE "${_registry}"
        "// AUTO-GENERATED by retropp_autoembed_assets for target '${_target}'. DO NOT EDIT.\n"
        "#include \"retropp/asset_registry.h\"\n"
        "${_reg_includes}"
        "namespace {\n"
        "const bool _retropp_assets_registered = [] {\n"
        "${_reg_body}"
        "    return true;\n"
        "}();\n"
        "}  // namespace\n")
    retropp_anchor_registry(${_target} "${_registry}" assets)
    target_sources(${_target} PRIVATE "${_registry}")
    target_include_directories(${_target} PRIVATE "${_gen_dir}")
endfunction()

# The register*-call analog of retropp_autoembed_assets, for VM ROUTINES / chiptune
# audio (the `.asm` ones). Scans registerRoutine(...) / registerAudio(...) calls (the path is the call's
# first string literal), resolves the embed/load policy exactly as the asset scan does
# (per-call AssetPolicy:: token > per-type default Embed), and acts on it per routine:
#   * LoadFromPath → COPY the .asm beside the binary (preserving its logical path), so the runtime
#                    assembles it from assetRoot() — the same copy the asset scan does for a file.
#   * Embed        → assemble the .asm to BYTECODE AT COMPILE TIME and register the bytes in the routine
#                    registry; ONLY the bytecode ships, the .asm never does. This is the producer for
#                    retropp::detail::findEmbeddedRoutine. Which assembler is the call's own ISA token
#                    (`Isa::Wdc65816` in a RoutineBinding, a registerAudio's Isa argument; for a driver
#                    image, its own `.isa` or its HostedDriverBinding's), read from the source text
#                    exactly as the policy token is: a call naming none is SM83, assembled by the
#                    engine's constexpr assembler in the generated header; a call naming
#                    Snaggletooth's ISA runs its assembler CLI at build
#                    time (cmake/bake_snaggletooth_routine.cmake), which also records where the bytes go.
# Only `.asm` paths are routines; a PCM container path (.wav/.ogg) is left to the asset side / its future
# arm. Conservative like the asset scan: a missing file is skipped (Embed → runtime disk read;
# LoadFromPath → the consumer's to ship), comments are stripped before matching, and a LoadFromPath
# routine is NEVER baked.
function(retropp_autoembed_routines _target)
    get_target_property(_srcs ${_target} SOURCES)
    if(NOT _srcs)
        return()
    endif()

    # Scan every register* call → its logical .asm path + resolved policy → the Embed / Copy set.
    set(_embed_paths "")
    set(_copy_paths "")
    foreach(_src ${_srcs})
        if(NOT IS_ABSOLUTE "${_src}")
            set(_src "${CMAKE_CURRENT_SOURCE_DIR}/${_src}")
        endif()
        if(NOT EXISTS "${_src}")
            continue()
        endif()
        # Re-run configure (so the scan re-reads the call sites) if a scanned source changes — otherwise
        # an edited register* policy/path would not re-bake until the next manual reconfigure.
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_src}")
        file(READ "${_src}" _t)
        string(REGEX REPLACE "/\\*[^*]*\\*+([^/*][^*]*\\*+)*/" "" _t "${_t}")
        string(REGEX REPLACE "//[^\n]*" "" _t "${_t}")
        # registerRoutine is a template (registerRoutine<Sig>(...)), so match the call's name up to the
        # statement's `;` rather than an immediate `(`; the path is the first string literal within.
        foreach(_fn registerRoutine registerAudio)
            string(REGEX MATCHALL "${_fn}[^;]*;" _calls "${_t}")
            foreach(_call ${_calls})
                string(REGEX MATCH "\"[^\"]*\"" _pathlit "${_call}")
                if(NOT _pathlit)
                    continue()
                endif()
                string(REGEX REPLACE "\"" "" _logical "${_pathlit}")
                # Only .asm paths are routines; a PCM container is not baked/copied here.
                if(NOT _logical MATCHES "\\.asm$")
                    continue()
                endif()
                if(_call MATCHES "AssetPolicy::Embed")
                    set(_eff "Embed")
                elseif(_call MATCHES "AssetPolicy::LoadFromPath")
                    set(_eff "LoadFromPath")
                else()
                    set(_eff "Embed")   # per-type default for a routine / chiptune driver
                endif()
                # The ISA the call names, kept per logical path for the bake below; none named is SM83.
                string(MAKE_C_IDENTIFIER "${_logical}" _key)
                if(_call MATCHES "Isa::Wdc65816")
                    set(_isa_of_${_key} "Wdc65816")
                elseif(_call MATCHES "Isa::Spc700")
                    set(_isa_of_${_key} "Spc700")
                else()
                    set(_isa_of_${_key} "Sm83")
                endif()
                if(_eff STREQUAL "Embed")
                    list(APPEND _embed_paths "${_logical}")
                else()
                    list(APPEND _copy_paths "${_logical}")
                endif()
            endforeach()
        endforeach()
        # Driver images (registerDriver): an `.asm` image assembles to bytecode, so it belongs here beside
        # the other routines, in the instruction set it is written in. Any other extension is raw bytes and
        # is the asset scan's.
        set(_drv_embed "")
        set(_drv_copy "")
        retropp_scan_driver_images("${_t}" _drv_embed _drv_copy)
        retropp_scan_driver_image_isas("${_t}")
        foreach(_logical IN LISTS _drv_embed)
            if(_logical MATCHES "\\.asm$")
                list(APPEND _embed_paths "${_logical}")
            endif()
        endforeach()
        foreach(_logical IN LISTS _drv_copy)
            if(_logical MATCHES "\\.asm$")
                list(APPEND _copy_paths "${_logical}")
            endif()
        endforeach()
    endforeach()
    if(_embed_paths)
        list(REMOVE_DUPLICATES _embed_paths)
    endif()
    if(_copy_paths)
        list(REMOVE_DUPLICATES _copy_paths)
    endif()

    # ── LoadFromPath → copy the .asm beside the binary — on Android into the APK's assets tree, at the same
    # logical path — so the runtime read (assetPath(logical), rooted at the executable directory by default;
    # on Android the logical path itself) finds it.
    if(ANDROID)
        set(_copy_root "${CMAKE_BINARY_DIR}/android/${_target}/assets")
    else()
        set(_copy_root "$<TARGET_FILE_DIR:${_target}>")
    endif()
    foreach(_logical ${_copy_paths})
        set(_abs "${CMAKE_SOURCE_DIR}/${_logical}")
        if(NOT EXISTS "${_abs}")
            continue()
        endif()
        get_filename_component(_dir "${_logical}" DIRECTORY)
        add_custom_command(TARGET ${_target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "${_copy_root}/${_dir}"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${_abs}" "${_copy_root}/${_logical}"
            COMMENT "Copying LoadFromPath routine '${_logical}' for ${_target}")
    endforeach()

    # ── Embed → assemble the .asm at compile time (constexpr SM83 assembler) and register the bytecode, with the address an ORG names.
    if(NOT _embed_paths)
        return()
    endif()
    set(_gen_dir "${CMAKE_CURRENT_BINARY_DIR}/autoroutines/${_target}")
    file(MAKE_DIRECTORY "${_gen_dir}/generated")
    set(_reg_includes "")
    set(_reg_body "")
    set(_gen_headers "")
    set(_layout_prev "")
    set(_idx 0)
    # Per-target symbol names, for the reason retropp_autoembed_assets states: these arrays are external,
    # and a library and an executable that both carry baked routines land in one program.
    string(MAKE_C_IDENTIFIER "${_target}" _ident)
    foreach(_logical ${_embed_paths})
        set(_abs "${CMAKE_SOURCE_DIR}/${_logical}")
        if(NOT EXISTS "${_abs}")
            message(STATUS "retropp_autoembed_routines(${_target}): Embed routine '${_logical}' not found "
                           "at '${_abs}' — skipped (falls back to the runtime disk read).")
            continue()
        endif()
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_abs}")
        set(_sym "retropp_routine_${_ident}_${_idx}")
        string(MAKE_C_IDENTIFIER "${_logical}" _key)
        set(_isa "${_isa_of_${_key}}")
        if(NOT _isa)
            set(_isa "Sm83")  # a driver image declared outside a HostedDriverBinding statement names none
        endif()
        if(NOT _isa STREQUAL "Sm83")
            # Snaggletooth's assembler, at build time: the CLI assembles the source, and the bake script
            # writes the header with the bytes, their origin and the ISA. Each bake reads the layout the
            # one before it wrote, so a target's routines without an ORG of their own are laid out in
            # turn from the arena's start and never overlap.
            if(_isa STREQUAL "Wdc65816")
                set(_cli cpu65816_asm)
            else()
                set(_cli spc700_asm)
            endif()
            set(_header "${_gen_dir}/generated/routine_${_idx}.h")
            set(_layout "${_gen_dir}/generated/layout_${_idx}.txt")
            retropp_assembler(${_cli} _asm_exe _asm_dep)
            add_custom_command(
                OUTPUT "${_header}" "${_layout}"
                COMMAND ${CMAKE_COMMAND}
                        -DASSEMBLER=${_asm_exe} -DSOURCE=${_abs} -DLOGICAL=${_logical}
                        -DSYMBOL=${_sym} -DISA=${_isa} -DHEADER=${_header}
                        -DLAYOUT_IN=${_layout_prev} -DLAYOUT_OUT=${_layout}
                        -P "${RETROPP_ENGINE_SOURCE_DIR}/cmake/bake_snaggletooth_routine.cmake"
                DEPENDS "${_abs}" ${_asm_dep} ${_layout_prev}
                        "${RETROPP_ENGINE_SOURCE_DIR}/cmake/bake_snaggletooth_routine.cmake"
                COMMENT "Assembling Embed routine '${_logical}' (${_isa}) for ${_target}"
                VERBATIM)
            list(APPEND _gen_headers "${_header}")
            set(_layout_prev "${_layout}")
            string(APPEND _reg_includes "#include \"generated/routine_${_idx}.h\"\n")
            string(APPEND _reg_body
                "    retropp::detail::registerEmbeddedRoutine(\"${_logical}\", "
                "retropp::generated::${_sym}.data(), retropp::generated::${_sym}.size(), "
                "retropp::detail::EmbeddedPlacement{.isa = retropp::generated::${_sym}_isa, "
                ".origin = retropp::generated::${_sym}_origin});\n")
            math(EXPR _idx "${_idx} + 1")
            continue()
        endif()
        # The .asm SOURCE as a constexpr char[] (each byte cast, so a high-bit UTF-8 byte in a comment
        # does not narrow), exactly as the engine's own preset-source codegen does.
        file(READ "${_abs}" _hex HEX)
        string(REGEX REPLACE "(..)" "char(0x\\1)," _bytes "${_hex}")
        file(WRITE "${_gen_dir}/generated/routine_${_idx}.h"
            "// AUTO-GENERATED by retropp_autoembed_routines for '${_logical}'. DO NOT EDIT.\n"
            "#pragma once\n#include <array>\n#include <cstddef>\n#include <cstdint>\n#include <optional>\n#include <string_view>\n"
            "#include \"src/vm/assembler.h\"\n#include \"src/vm/gameboy/gb_symbols.h\"\n"
            "#include \"src/vm/gameboy/sm83_assembler.h\"\n"
            "namespace retropp::generated {\n"
            "inline constexpr char ${_sym}_chars[] = { ${_bytes} char(0x00) };\n"
            "inline constexpr std::string_view ${_sym}_src{${_sym}_chars, sizeof(${_sym}_chars) - 1};\n"
            "// Assemble at compile time in the SM83 ISA; a constexpr std::vector cannot persist to\n"
            "// runtime, so its size seeds the fixed array its bytes are copied into.\n"
            "inline constexpr std::size_t ${_sym}_size =\n"
            "    retropp::vm::assembleSm83(${_sym}_src, retropp::vm::gbHardwareSymbols()).bytes.size();\n"
            "// The address the source names with ORG, carried to placement; nothing when it names none.\n"
            "inline constexpr std::optional<std::uint32_t> ${_sym}_origin =\n"
            "    retropp::vm::assembleSm83(${_sym}_src, retropp::vm::gbHardwareSymbols()).origin;\n"
            "inline constexpr std::array<std::uint8_t, ${_sym}_size> ${_sym} = [] {\n"
            "    std::array<std::uint8_t, ${_sym}_size> out{};\n"
            "    const retropp::vm::AssembledRoutine r =\n"
            "        retropp::vm::assembleSm83(${_sym}_src, retropp::vm::gbHardwareSymbols());\n"
            "    for (std::size_t i = 0; i < ${_sym}_size; ++i) out[i] = r.bytes[i];\n"
            "    return out;\n"
            "}();\n"
            "}  // namespace retropp::generated\n")
        string(APPEND _reg_includes "#include \"generated/routine_${_idx}.h\"\n")
        string(APPEND _reg_body
            "    retropp::detail::registerEmbeddedRoutine(\"${_logical}\", "
            "retropp::generated::${_sym}.data(), retropp::generated::${_sym}.size(), "
            "retropp::generated::${_sym}_origin "
            "? std::optional<retropp::detail::EmbeddedPlacement>{retropp::detail::EmbeddedPlacement{"
            ".isa = retropp::Isa::Sm83, .origin = *retropp::generated::${_sym}_origin}} "
            ": std::nullopt);\n")
        math(EXPR _idx "${_idx} + 1")
    endforeach()
    if(_idx EQUAL 0)
        return()
    endif()

    set(_registry "${_gen_dir}/_retropp_routine_registry.cpp")
    file(WRITE "${_registry}"
        "// AUTO-GENERATED by retropp_autoembed_routines for target '${_target}'. DO NOT EDIT.\n"
        "#include \"retropp/routine_registry.h\"\n"
        "${_reg_includes}"
        "namespace {\n"
        "const bool _retropp_routines_registered = [] {\n"
        "${_reg_body}"
        "    return true;\n"
        "}();\n"
        "}  // namespace\n")
    retropp_anchor_registry(${_target} "${_registry}" routines)
    target_sources(${_target} PRIVATE "${_registry}")
    # The NDK's clang counts more evaluation steps through its C++ library's string comparisons than other
    # compilers do, and a routine of a few thousand characters goes past its default limit of 1,048,576
    # while the generated header assembles it. On Android the target's limit is four times that.
    if(ANDROID)
        target_compile_options(${_target} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fconstexpr-steps=4194304>)
    endif()
    if(_gen_headers)
        # The registry TU includes headers the bake writes at build time, so it is compiled after them.
        set_source_files_properties("${_registry}" PROPERTIES OBJECT_DEPENDS "${_gen_headers}")
        target_sources(${_target} PRIVATE ${_gen_headers})
    endif()
    # The generated TU compiles the engine's INTERNAL constexpr assembler (src/vm/...) over the source —
    # the engine source root resolves the `src/...` includes; _gen_dir resolves the per-routine generated
    # headers. RETROPP_ENGINE_SOURCE_DIR points at the engine tree even when a consumer is the top-level
    # project (where CMAKE_SOURCE_DIR would be the consumer's root, and the src/... includes would not
    # resolve); for the engine's own examples the two are identical, so this is a no-op for them.
    target_include_directories(${_target} PRIVATE "${_gen_dir}" "${RETROPP_ENGINE_SOURCE_DIR}")
endfunction()

# Auto-apply the asset embed/copy scan to EVERY target that links the engine — so a consumer never writes
# a build rule to embed or copy an asset; the code's policy alone drives the build. Deferred to the end of
# the top-level directory so it sees every target defined after the engine (the demos, the tests, and a
# downstream game's own targets). A target with no asset calls scans to a no-op.
function(retropp_finalize_assets)
    get_property(_targets DIRECTORY "${CMAKE_SOURCE_DIR}" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(_t ${_targets})
        if(_t STREQUAL "retroppengine")
            continue()  # the engine library defines the loaders themselves; never scan its own sources
        endif()
        get_target_property(_type ${_t} TYPE)
        if(_type STREQUAL "UTILITY" OR _type STREQUAL "INTERFACE_LIBRARY")
            continue()
        endif()
        get_target_property(_libs ${_t} LINK_LIBRARIES)
        if(_libs AND _libs MATCHES "retropp")
            retropp_autoembed_assets(${_t})
            retropp_autoembed_routines(${_t})
        endif()
    endforeach()
endfunction()
cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL retropp_finalize_assets)

set(RETROPP_SHADER_STEMS blit.vert blit.frag blit_fractional.frag tile.vert tile.frag sprite.vert sprite.frag
                       sprite_below.frag
                       sprite_emission.frag sprite_history.vert sprite_history.frag raster.frag
                       postprocess.vert region_batch.vert displace.frag ripple.frag colorfill.frag
                       colorfill_gather.frag gleam.frag saturation.frag swirl.frag
                       emission_extract.frag emission_extract_rect.vert emission_extract_rect.frag
                       emission_blur.frag emission_composite.frag
                       halo_composite.vert halo_composite.frag
                       region_select.frag
                       region_select_curve.frag region_select_curve_mask.frag region_stencil.frag
                       region_stencil_curve.frag region_stencil_curve_mask.frag blend.frag)
set(_retropp_shader_headers "")
foreach(_stem IN LISTS RETROPP_SHADER_STEMS)
    string(REPLACE "." "_" _ns "${_stem}")
    retropp_generate_shader(
        STEM ${_stem}
        SRC  "${CMAKE_CURRENT_SOURCE_DIR}/shaders/src/${_stem}.hlsl"
        OUT  "${CMAKE_CURRENT_BINARY_DIR}/generated-shaders/shaders/generated/${_ns}.h"
        HEADERS_VAR _retropp_shader_headers)
endforeach()
add_custom_target(retropp-shaders DEPENDS ${_retropp_shader_headers})

# ── Shipped engine target ───────────────────────────────────────────────────────
# Static library consumers link. The retropp::engine alias is the surface consumers
# link against — a missing target then fails at configure time with a clear name.
# The platform layer (SdlPlatform) is compiled on every platform so its live SDL_GPU
# usage cannot silently rot; the live device is exercised by the window demo, never
# in CI (CI runs the headless suites against MockPlatform).
# ── The transport ────────────────────────────────────────────────────────────────
# Its own static library, linked PRIVATE into the engine below. An archive member reaches a link only to
# satisfy an undefined symbol, so a game that names nothing under retropp::net carries no socket — and
# that holds with no build flag for a consumer to set and no option for one to forget.
#
# Deliberately NOT anchored: retropp_anchor_registry exists to defeat archive pruning for the
# registries, and here pruning is the property. net_linkage_no_transport_symbols measures it.
#
# Exactly one socket implementation compiles. Both files also guard their own bodies, so the archive is
# well-formed whichever way a consumer's build reaches it.
if(WIN32)
    set(_retropp_net_sources src/net/socket_win32.cpp src/net/in_process.cpp)
else()
    set(_retropp_net_sources src/net/socket_posix.cpp src/net/in_process.cpp)
endif()
# What a game holds: streams, listeners and datagram sockets over the socket seam. Dialing with TLS is a
# file of its own, so a binary that never names it links no TLS and records no TLS library —
# net_linkage_plain_stream_has_no_tls measures that.
# The address helpers include no OS header, so a binary that calls only them links no socket.
list(APPEND _retropp_net_sources src/net/connection.cpp src/net/open_tls.cpp src/net/address.cpp)
# A game's message map and the frame a message crosses the wire as. They include no OS header, so a binary
# that declares messages and opens nothing links no socket.
list(APPEND _retropp_net_sources src/net/messages.cpp)
# A link, its peers and its thread. A file of its own, so a binary that opens streams and never names a link
# carries no link and starts no thread; net_linkage_plain_stream_has_no_link measures that.
list(APPEND _retropp_net_sources src/net/link.cpp)
# TLS layers over the socket seam rather than replacing it, so its per-platform file joins the same
# archive. Exactly one of these compiles per platform; on Android it reaches the device's own provider
# through the JVM, with the Wi-Fi multicast lock a bound datagram socket holds beside it.
if(APPLE)
    list(APPEND _retropp_net_sources src/net/tls_securetransport.cpp)
    set(RETROPP_TLS_STACK "SecureTransport")
elseif(WIN32)
    list(APPEND _retropp_net_sources src/net/tls_schannel.cpp)
    set(RETROPP_TLS_STACK "SChannel")
elseif(ANDROID)
    list(APPEND _retropp_net_sources src/net/tls_android.cpp src/net/wifi_multicast_lock.cpp)
    set(RETROPP_TLS_STACK "javax.net.ssl (the device's provider)")
else()
    # The system's own OpenSSL, which every desktop Linux already carries — a declared dependency for a
    # game that opts into the transport rather than a free one. Required rather than optional on purpose:
    # a platform whose TLS quietly did not build would take its cases with it, and a measurement that can
    # be absent measures nothing.
    find_package(OpenSSL REQUIRED)
    list(APPEND _retropp_net_sources src/net/tls_openssl.cpp)
    set(RETROPP_TLS_STACK "OpenSSL ${OPENSSL_VERSION}")
endif()
add_library(retropp-net STATIC ${_retropp_net_sources})
target_compile_features(retropp-net PUBLIC cxx_std_20)
target_include_directories(retropp-net PRIVATE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
retropp_set_warnings(retropp-net)
if(WIN32)
    # An import library: it contributes to a binary's import table only when a symbol is used, so a
    # consumer that links the archive and calls nothing in it pays nothing for this either. iphlpapi is
    # the interface query's, on the same terms.
    target_link_libraries(retropp-net PRIVATE ws2_32 iphlpapi)
endif()
if(APPLE)
    # The OS's own TLS, dynamically linked. A framework on this archive's link line reaches every
    # consumer, so -dead_strip_dylibs up in the link-options block is what keeps an uninterested binary
    # from recording a dependency on it; net_linkage_no_transport_symbols measures that it works.
    target_link_libraries(retropp-net PRIVATE "-framework Security" "-framework CoreFoundation")
elseif(WIN32)
    # The OS's own TLS, its certificate handling, and the two key stores a server identity's key is
    # removed from — all through import libraries, so the same property the socket library has holds here
    # without a link flag to arrange it, and a binary that calls none of them imports none of them.
    target_link_libraries(retropp-net PRIVATE secur32 crypt32 ncrypt advapi32)
elseif(ANDROID)
    # The provider is the device's, reached through the JVM SDL holds, so no library is linked for it; SDL's
    # headers answer the JNI environment of the calling thread.
    target_link_libraries(retropp-net PRIVATE SDL3::SDL3)
else()
    # The same arrangement in this platform's idiom: the libraries reach every consumer's link line, and
    # --as-needed up in the link-options block is what keeps an uninterested binary from recording
    # either one.
    target_link_libraries(retropp-net PRIVATE OpenSSL::SSL OpenSSL::Crypto)
endif()

add_library(retroppengine STATIC
    src/version.cpp
    src/clock.cpp
    src/input.cpp
    src/run_loop.cpp
    src/input_actions.cpp
    src/source_capture.cpp
    src/touch_recognizer.cpp
    src/virtual_controls.cpp
    src/typing_keys.cpp
    src/analog_response.cpp
    src/windowed_host.cpp
    src/window.cpp
    src/icon.cpp
    src/program_icon_registry.cpp
    src/sdl_platform.cpp
    src/draw_state.cpp
    src/frame_timing.cpp
    src/output_rect.cpp
    src/frame_acquire.cpp
    src/interpolation.cpp
    src/engine_config.cpp
    src/renderer.cpp
    src/shader_registry.cpp
    src/asset_registry.cpp
    src/routine_registry.cpp
    src/image.cpp
    src/tilemap.cpp
    src/animation.cpp
    src/vibration.cpp
    src/tween.cpp
    src/curve.cpp
    src/path_walker.cpp
    src/sprite_path.cpp
    src/sprite_mask.cpp
    src/durable_file.cpp
    src/save_store.cpp
    src/user_files.cpp
    src/data_library.cpp
    src/worker_pool.cpp
    src/audio/audio_system.cpp
    src/audio/audio_mixer.cpp
    src/audio/audio_library.cpp
    src/audio/audio_library_pcm.cpp
    src/audio/pcm_decode.cpp
    src/audio/gb_audio.cpp
    src/audio/snes/brr.cpp
    src/audio/snes/default_driver.cpp
    src/audio/snes/sample_cache.cpp
    src/audio/snes/sample_stream.cpp
    src/vm/gameboy/sameboy_machine.cpp
    src/vm/gameboy/sameboy_backend.cpp
    src/vm/snes/snes_backend.cpp
    src/vm/snes/snes_image.cpp
    src/vm/gameboy/gb_routines.cpp
    src/vm/vm.cpp
    src/vm/vm_runner.cpp
    src/vm/save_writer.cpp
    src/platform.cpp)
add_library(retropp::engine ALIAS retroppengine)
target_include_directories(retroppengine PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
# Private: the renderer #includes the generated shader headers under shaders/generated/.
# They are generated into the build tree (BEFORE keeps that copy authoritative) by the
# retropp-shaders target. Not part of the public interface — consumers never see them.
target_include_directories(retroppengine BEFORE PRIVATE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/generated-shaders>)
target_include_directories(retroppengine PRIVATE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>)
add_dependencies(retroppengine retropp-shaders)
# The display's refresh signal on Apple platforms: a CADisplayLink made from the window on macOS and from the
# window's screen on iOS, which AppKit, UIKit and Core Animation offer only to Objective-C. One Objective-C++ file,
# compiled with ARC, on Apple platforms only (the language is enabled beside project() above); elsewhere
# src/sdl_platform.cpp carries the link's no-op realization and the platform paces by timer.
if(APPLE)
    target_sources(retroppengine PRIVATE src/sdl_platform_display_link.mm)
    set_source_files_properties(src/sdl_platform_display_link.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    if(IOS)
        target_link_libraries(retroppengine PRIVATE "-framework QuartzCore" "-framework UIKit")
        # The home screen's icon by name — one of the program's named icons shown on it, and the program's own handed
        # back — which UIKit offers only to Objective-C.
        target_sources(retroppengine PRIVATE src/sdl_platform_alternate_icon.mm)
        set_source_files_properties(src/sdl_platform_alternate_icon.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    else()
        target_link_libraries(retroppengine PRIVATE "-framework QuartzCore" "-framework AppKit")
        # The Dock tile for the window's icon — a built-in icon's PNG shown on it, and the tile handed back to the
        # application's own — which AppKit offers only to Objective-C.
        target_sources(retroppengine PRIVATE src/sdl_platform_dock_icon.mm)
        set_source_files_properties(src/sdl_platform_dock_icon.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    endif()
endif()
# On Android a LoadFromPath asset is inside the APK, and the loaders read it through SDL's file stream; the
# one file that does is compiled there only (src/android_assets.h). The gate every machine thread parks at
# while the program is off the screen is Android's alone (src/app_lifecycle.h), and so is the launcher's icon by
# name, an activity alias per icon switched through the package manager (src/android_icon.h).
if(ANDROID)
    target_sources(retroppengine PRIVATE src/android_assets.cpp src/app_lifecycle.cpp src/android_icon.cpp)
endif()

# ── Custom-shader parameter reflection ────────────────────────────────────────────
# gen_effect_fields.cmake reflects every custom shader's own cbuffer into ScreenSpaceEffect's param union
# (custom_effect_fields.inc, #include'd INSIDE the struct) + one packer each (custom_effect_packers.h).
# ONE shared generated set on a PUBLIC include dir → the engine library AND every consumer compile the
# SAME ScreenSpaceEffect layout (ODR-safe; the engine builds from source in the consumer's tree). The
# files are produced at the END of this CMakeLists (after every target's custom shaders are known).
# CACHE INTERNAL so retropp_finalize_effect_fields (deferred into the top-level directory, where it runs in
# the consumer's scope) still sees these paths. Same treatment RETROPP_ENGINE_SOURCE_DIR / the shader
# format+tool-args vars get, for the same cross-scope reason.
set(RETROPP_EFFECT_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated-effect" CACHE INTERNAL "Retro++ effect-reflection output dir")
set(RETROPP_EFFECT_FIELDS  "${RETROPP_EFFECT_GEN_DIR}/retropp/generated/custom_effect_fields.inc" CACHE INTERNAL "Retro++ effect fields include")
set(RETROPP_EFFECT_PACKERS "${RETROPP_EFFECT_GEN_DIR}/retropp/generated/custom_effect_packers.h" CACHE INTERNAL "Retro++ effect packers header")
file(MAKE_DIRECTORY "${RETROPP_EFFECT_GEN_DIR}/retropp/generated")
target_include_directories(retroppengine PUBLIC
    $<BUILD_INTERFACE:${RETROPP_EFFECT_GEN_DIR}>)
target_compile_features(retroppengine PUBLIC cxx_std_20)
# PUBLIC: SdlPlatform's headers expose SDL types, and consumers inherit SDL when they
# link the engine.
target_link_libraries(retroppengine PUBLIC SDL3::SDL3)
# PUBLIC: the engine owns the SDL entry point. SDL_MAIN_HANDLED stops SDL's headers from redefining
# `main`, and SdlPlatform calls SDL_SetMainReady() before SDL_Init — so a game writes a plain main()
# with no SDL_main.h include and no SDL_SetMainReady() call. Propagates to every consumer TU on the
# command line, before any SDL header is included. On Android a program is the shared library SDL's
# activity loads, and retropp_add_program links in src/android_entry.c, whose SDL_main forwards to the
# game's main(); on iOS retropp_add_program links src/ios_entry.c and names its function the link's entry
# point, so UIKit owns the process and the game's main() is called once the app has launched. The game's own
# line is the same on every platform.
target_compile_definitions(retroppengine PUBLIC SDL_MAIN_HANDLED)
# PRIVATE: lodepng backs image.cpp's decode; no public header exposes a lodepng symbol, so it
# stays an implementation detail consumers link transitively but never see.
target_link_libraries(retroppengine PRIVATE retropp-lodepng)
# PRIVATE: the audio-pack backend's WAV/OGG decoders back src/audio/pcm_decode.cpp; no public header
# exposes a decoder symbol, so consumers link them transitively but never see them.
target_link_libraries(retroppengine PRIVATE retropp-audiodecode)
# PRIVATE: the transport is an implementation detail the engine's own networking layers sit on; no
# public header exposes a retropp::net symbol. The archive rides every consumer's link line and
# contributes nothing to a binary that names none of it.
target_link_libraries(retroppengine PRIVATE retropp-net)
# PRIVATE: SameBoy is the VM backend's emulation core; the internal src/vm/ wrapper is
# the only engine code that touches it. No public header exposes a GB_* symbol, so it stays an
# implementation detail consumers link transitively but never see.
target_link_libraries(retroppengine PRIVATE retropp-sameboy snaggletooth::snaggletooth)
# PRIVATE: the SNES backend assembles a routine's 65816 source through Snaggletooth's assembler, as the
# Game Boy backend assembles SM83 through the engine's own. No public header exposes an assembler symbol.
target_link_libraries(retroppengine PRIVATE snaggletooth_cpu65816)
# Bake the engine's own VM routine .asm files into constexpr char[] SOURCE headers, so the
# constexpr SM83 assembler (sm83_assembler.h) turns them into embedded bytecode AT COMPILE TIME
# (gb_routines.cpp registers from the baked bytes) with no runtime .asm read. The .asm file stays the
# source of truth; this only exposes its text to the compiler. Re-runs configure if a baked .asm
# changes. The generated header is retropp/generated/gb_routine_sources.h.
set(RETROPP_ROUTINE_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated-routines")
file(MAKE_DIRECTORY "${RETROPP_ROUTINE_GEN_DIR}/retropp/generated")
set(_routine_hdr "${RETROPP_ROUTINE_GEN_DIR}/retropp/generated/gb_routine_sources.h")
# One single string (not a CMake list) so the literal ';' terminators survive the write; the body is
# written QUOTED for the same reason. Each source byte is emitted as char(0xNN) — an explicit cast, so
# a high-bit byte (e.g. a UTF-8 em-dash in an .asm comment) does not narrow into the signed char array.
set(_routine_body "// AUTO-GENERATED by CMake. DO NOT EDIT. The .asm files under src/vm/gameboy/\n// routines/ are the source of truth; this only exposes their text to the constexpr SM83 assembler.\n#pragma once\n#include <cstddef>\n#include <string_view>\n\nnamespace retropp::sameboy::routinesrc {\n")
foreach(_r div_rng=divRng tone=tone)
    string(REPLACE "=" ";" _kv "${_r}")
    list(GET _kv 0 _file)
    list(GET _kv 1 _sym)
    set(_path "${CMAKE_CURRENT_SOURCE_DIR}/src/vm/gameboy/routines/${_file}.asm")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_path}")
    file(READ "${_path}" _hex HEX)
    string(REGEX REPLACE "(..)" "char(0x\\1)," _bytes "${_hex}")
    string(APPEND _routine_body "inline constexpr char ${_sym}Chars[] = { ${_bytes} char(0x00) };\n")
    string(APPEND _routine_body "inline constexpr std::string_view ${_sym}Source{${_sym}Chars, sizeof(${_sym}Chars) - 1};\n")
endforeach()
string(APPEND _routine_body "}  // namespace retropp::sameboy::routinesrc\n")
file(WRITE "${_routine_hdr}" "${_routine_body}")
target_include_directories(retroppengine PRIVATE "${RETROPP_ROUTINE_GEN_DIR}")

# The engine's default SNES sound driver (src/audio/snes/driver/) is assembled at build time by
# Snaggletooth's assemblers — the 65816 init and tick with cpu65816_asm, the SPC700 sound program with
# spc700_asm — through the same bake script every Embed driver image goes through, into headers under
# retropp/generated/ that src/audio/snes/default_driver.cpp registers from. Each source says its ORG, so
# the bakes share no layout. A cross build runs the assemblers from the host build retropp-host-tools
# arranges (retropp_assembler names the executable and the dependency per configure).
set(_snes_driver_headers "")
foreach(_img init=cpu65816_asm tick=cpu65816_asm sound=spc700_asm)
    string(REPLACE "=" ";" _kv "${_img}")
    list(GET _kv 0 _name)
    list(GET _kv 1 _cli)
    set(_src "${CMAKE_CURRENT_SOURCE_DIR}/src/audio/snes/driver/${_name}.asm")
    set(_hdr "${RETROPP_ROUTINE_GEN_DIR}/retropp/generated/snes_sound_driver_${_name}.h")
    set(_layout "${RETROPP_ROUTINE_GEN_DIR}/retropp/generated/snes_sound_driver_${_name}.layout")
    if(_cli STREQUAL "spc700_asm")
        set(_isa "Spc700")
    else()
        set(_isa "Wdc65816")
    endif()
    retropp_assembler(${_cli} _asm_exe _asm_dep)
    add_custom_command(
        OUTPUT "${_hdr}" "${_layout}"
        COMMAND ${CMAKE_COMMAND}
                -DASSEMBLER=${_asm_exe} -DSOURCE=${_src}
                -DLOGICAL=src/audio/snes/driver/${_name}.asm
                -DSYMBOL=snesSoundDriver_${_name} -DISA=${_isa} -DHEADER=${_hdr}
                -DLAYOUT_IN= -DLAYOUT_OUT=${_layout}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/bake_snaggletooth_routine.cmake"
        DEPENDS "${_src}" ${_asm_dep} "${CMAKE_CURRENT_SOURCE_DIR}/cmake/bake_snaggletooth_routine.cmake"
        COMMENT "Assembling the default SNES sound driver's ${_name} (${_isa})"
        VERBATIM)
    list(APPEND _snes_driver_headers "${_hdr}")
endforeach()
target_sources(retroppengine PRIVATE ${_snes_driver_headers})
set_source_files_properties(src/audio/snes/default_driver.cpp PROPERTIES OBJECT_DEPENDS "${_snes_driver_headers}")

# The Game Boy diagnostic-tone AUDIO preset (src/audio/gb_audio.cpp) reads its .asm from this
# directory at registration. The VM routine presets (gb_routines.cpp) embed at compile time (above)
# and don't use it. PRIVATE.
target_compile_definitions(retroppengine PRIVATE
    RETROPP_VM_GAMEBOY_ROUTINES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src/vm/gameboy/routines")
retropp_set_warnings(retroppengine)

# ── Test-tooling target ──────────────────────────────────────────────────────────
# The fidelity-harness wrapper's home. Always defined (so the link surface exists
# in every mode), but NEVER linked into a shipped game binary — only into test
# executables. Currently a stub TU.
add_library(retropp-testkit STATIC testkit/src/testkit_stub.cpp)
add_library(retropp::testkit ALIAS retropp-testkit)
target_include_directories(retropp-testkit PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/testkit/include>)
target_compile_features(retropp-testkit PUBLIC cxx_std_20)
retropp_set_warnings(retropp-testkit)

# ── Engine tests (mode 1 only by default) ────────────────────────────────────────
# GoogleTest is fetched only inside this branch, so a mode-3 consumer building
# without engine tests pulls no test dependency.
if(RETROPP_BUILD_TESTS)
    include(FetchContent)
    FetchContent_Declare(
        googletest
        GIT_REPOSITORY https://github.com/google/googletest.git
        GIT_TAG        v1.15.2
        GIT_SHALLOW    TRUE
    )
    set(BUILD_GMOCK   OFF CACHE BOOL "" FORCE)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)

    enable_testing()

    # The static-library consumer fixture for the registry link surface. A consumer that puts its
    # registering code in a library — so an executable and a test binary can link the same code — is the
    # documented shape, and it is the one shape where a generated registry TU can be pruned out of the
    # link. Building it here keeps that path exercised on every platform: registry_linkage_test.cpp links
    # this archive and asserts all three registries arrive. It links the engine so the deferred asset and
    # routine scans pick it up; the shader scan is per-target and called directly.
    add_library(retropp-registry-linkage-fixture STATIC
        tests/registry_linkage/registry_linkage_fixture.cpp)
    target_link_libraries(retropp-registry-linkage-fixture PRIVATE retropp::engine)
    # A static library cannot link its own dependencies, so even a PRIVATE one is handed to consumers to
    # link — and the test executable already names the engine itself, which puts the archive on its link
    # line twice. Clearing the propagated libraries drops the duplicate; the anchors are INTERFACE link
    # OPTIONS, a separate property, and are unaffected.
    set_target_properties(retropp-registry-linkage-fixture PROPERTIES INTERFACE_LINK_LIBRARIES "")
    target_compile_features(retropp-registry-linkage-fixture PUBLIC cxx_std_20)
    retropp_set_warnings(retropp-registry-linkage-fixture)
    retropp_autocompile_shaders(retropp-registry-linkage-fixture)

    retropp_add_program(retroppengine-tests PACKAGE org.retropp.tests LABEL "Polyrhythm tests"
        ICON tests/fixtures/icon/polyrhythm-1024.png APPLE_ICON tests/fixtures/icon/polyrhythm.icns
        ALTERNATE_ICONS tests/fixtures/icon/night.png tests/fixtures/icon/dawn.png
        APPLE_ALTERNATE_ICONS tests/fixtures/icon/night.icns SOURCES
        tests/smoke_test.cpp
        tests/run_loop_test.cpp
        tests/timing_test.cpp
        tests/frame_timing_test.cpp
        tests/interpolation_test.cpp
        tests/declared_cadence_test.cpp
        tests/input_test.cpp
        tests/analog_input_test.cpp
        tests/touch_test.cpp
        tests/analog_response_test.cpp
        tests/cursor_visibility_test.cpp
        tests/window_chrome_test.cpp
        tests/window_position_test.cpp
        tests/window_icon_test.cpp
        tests/named_icon_test.cpp
        tests/action_map_test.cpp
        tests/source_capture_test.cpp
        tests/engine_config_test.cpp
        tests/windowed_host_test.cpp
        tests/app_lifecycle_test.cpp
        tests/screen_test.cpp
        tests/android_keyboard_test.cpp
        tests/canvas_test.cpp
        tests/region_measure_test.cpp
        tests/virtual_controls_test.cpp
        tests/pacing_test.cpp
        tests/geometry_test.cpp
        tests/output_test.cpp
        tests/viewport_test.cpp
        tests/shader_format_test.cpp
        tests/draw_state_test.cpp
        tests/tilemap_test.cpp
        tests/tilemap_catalog_test.cpp
        tests/palette_test.cpp
        tests/tile_attributes_test.cpp
        tests/sprite_test.cpp
        tests/sprite_transform_test.cpp
        tests/sprite_anchor_test.cpp
        tests/sprite_mask_test.cpp
        tests/shape_points_contains_test.cpp
        tests/registry_linkage_test.cpp
        tests/driver_image_scan_test.cpp
        tests/user_files_test.cpp
        tests/data_library_test.cpp
        tests/frame_finish_test.cpp
        tests/postprocess_test.cpp
        tests/ripple_effect_test.cpp
        tests/ripple_aspect_test.cpp
        tests/colorfill_effect_test.cpp
        tests/colorfill_gather_test.cpp
        tests/gleam_effect_test.cpp
        tests/saturation_effect_test.cpp
        tests/bloom_effect_test.cpp
        tests/glow_effect_test.cpp
        tests/emission_chain_test.cpp
        tests/emission_atlas_test.cpp
        tests/sprite_region_emission_test.cpp
        tests/sprite_region_field_demand_test.cpp
        tests/sprite_emission_atlas_placement_test.cpp
        tests/sprite_halo_field_test.cpp
        tests/sprite_halo_device_test.cpp
        tests/sprite_below_emission_test.cpp
        tests/swirl_effect_test.cpp
        tests/blend_mode_test.cpp
        tests/blend_alpha_composite_test.cpp
        tests/sprite_concave_silhouette_test.cpp
        tests/custom_stage_test.cpp
        tests/custom_emission_test.cpp
        tests/custom_history_test.cpp
        tests/sprite_region_custom_test.cpp
        tests/custom_history_sprite_test.cpp
        tests/custom_below_emission_test.cpp
        tests/custom_layer_emission_test.cpp
        tests/image_test.cpp
        tests/image_rgba_decode_test.cpp
        tests/image_subbyte_rows_test.cpp
        tests/palette_image_slice_test.cpp
        tests/transparent_indices_test.cpp
        tests/atlas_transparency_test.cpp
        tests/atlas_slice_test.cpp
        tests/animation_test.cpp
        tests/vibration_test.cpp
        tests/tween_test.cpp
        tests/curve_test.cpp
        tests/path_walker_test.cpp
        tests/sprite_path_test.cpp
        tests/sprite_path_exactness_test.cpp
        tests/portable_install_test.cpp
        tests/portable_name_clash_test.cpp
        tests/vm_machine_test.cpp
        tests/vm_host_test.cpp
        tests/return_landing_test.cpp
        tests/host_rom_test.cpp
        tests/rom_run_test.cpp
        tests/tick_advance_test.cpp
        tests/guest_escape_test.cpp
        tests/sameboy_escape_test.cpp
        tests/escape_table_threads_test.cpp
        tests/guest_watch_test.cpp
        tests/sameboy_watch_test.cpp
        tests/sameboy_state_test.cpp
        tests/raster_content_test.cpp
        tests/image_layer_test.cpp
        tests/guest_input_test.cpp
        tests/vm_save_data_test.cpp
        tests/vm_state_test.cpp
        tests/snaggletooth_link_test.cpp
        tests/snes_backend_run_test.cpp
        tests/snes_backend_frame_test.cpp
        tests/snes_backend_input_test.cpp
        tests/snes_backend_save_test.cpp
        tests/snes_state_test.cpp
        tests/snes_backend_places_test.cpp
        tests/snes_regions_test.cpp
        tests/snes_backend_routines_test.cpp
        tests/snes_routine_embed_scan_test.cpp
        tests/snes_routine_long_return_test.cpp
        tests/snes_backend_escape_test.cpp
        tests/snes_backend_watch_test.cpp
        tests/snes_backend_nesting_test.cpp
        tests/snes_backend_driver_test.cpp
        tests/snes_vm_test.cpp
        tests/snes_backend_audio_test.cpp
        tests/snes_apu_places_test.cpp
        tests/snes_chiptune_test.cpp
        tests/snes_audio_unit_test.cpp
        tests/snes_sampler_test.cpp
        tests/snes_stream_test.cpp
        tests/snes_sample_cache_test.cpp
        tests/snes_no_refusal_test.cpp
        tests/net_socket_test.cpp
        tests/net_tls_test.cpp
        tests/net_tls_trust_roots_test.cpp
        tests/net_connection_test.cpp
        tests/net_socket_options_test.cpp
        tests/net_open_trust_roots_test.cpp
        tests/net_address_test.cpp
        tests/net_android_test.cpp
        tests/messages_wire_test.cpp
        tests/link_test.cpp
        tests/link_datagram_test.cpp
        tests/vm_frame_sink_test.cpp
        tests/vm_audio_switch_test.cpp
        tests/vm_video_weave_test.cpp
        tests/guest_nesting_test.cpp
        tests/sameboy_nesting_test.cpp
        tests/region_map_test.cpp
        tests/region_access_test.cpp
        tests/gb_regions_test.cpp
        tests/cycle_budget_test.cpp
        tests/snes_timing_test.cpp
        tests/machine_clock_test.cpp
        tests/vm_runner_test.cpp
        tests/worker_pool_test.cpp
        tests/free_run_park_test.cpp
        tests/driver_hosting_vm_test.cpp
        tests/driver_registration_test.cpp
        tests/driver_mixed_images_test.cpp
        tests/driver_hosting_system_test.cpp
        tests/sm83_assembler_test.cpp
        tests/asm_pipeline_test.cpp
        tests/sm83_assembler_origin_test.cpp
        tests/gb_routine_origin_test.cpp
        tests/ring_buffer_test.cpp
        tests/audio_system_test.cpp
        tests/audio_mixer_test.cpp
        tests/audio_system_auto_close_test.cpp
        tests/audio_multivoice_test.cpp
        tests/lane_underflow_test.cpp
        tests/hosted_driver_threads_test.cpp
        tests/hosted_driver_underflow_test.cpp
        tests/audio_stats_test.cpp
        tests/audio_production_thread_test.cpp
        tests/audio_library_test.cpp
        tests/audio_waveform_diag_test.cpp
        tests/audio_pcm_pack_test.cpp
        tests/routine_embed_scan_test.cpp
        tests/transform_test.cpp
        tests/region_effect_test.cpp
        tests/region_scissor_test.cpp
        tests/region_batching_test.cpp
        tests/curve_region_test.cpp
        tests/curve_mask_test.cpp
        tests/stencil_test.cpp
        tests/golden_readback_test.cpp
        tests/render_stats_test.cpp
        tests/renderer_cache_rekey_test.cpp
        tests/tile_upload_skip_test.cpp
        tests/sprite_upload_skip_test.cpp
        tests/frame_fingerprint_test.cpp
        tests/compose_skip_test.cpp
        tests/store_upload_growth_test.cpp
        tests/atlas_pack_test.cpp
        tests/atlas_release_test.cpp
        tests/palette_update_test.cpp
        tests/sprite_instancing_test.cpp
        tests/color_parity_layer_test.cpp
        tests/sprite_blend_test.cpp
        tests/half_subtract_blend_test.cpp
        tests/blend_empty_destination_test.cpp
        tests/accumulator_identity_test.cpp
        tests/sprite_effects_test.cpp
        tests/sprite_effects_custom_test.cpp
        tests/sprite_effects_below_test.cpp
        tests/sprite_effects_below_closeout_test.cpp
        tests/literal_path_test.cpp
        tests/asset_policy_test.cpp
        tests/asset_registry_test.cpp
        tests/row_data_table_test.cpp
        tests/save_store_test.cpp
        tests/exit_guard_test.cpp
        tests/exit_multitick_test.cpp
        tests/fractional_scaling_test.cpp
        tests/fractional_scaling_device_test.cpp
        tests/viewport_resize_test.cpp
        tests/viewport_resize_device_test.cpp
        tests/vibration_shutdown_stop_test.cpp
        tests/text_input_test.cpp
        tests/pointer_modes_test.cpp
        tests/platform_refresh_test.cpp
        tests/display_link_test.cpp
        tests/frame_acquire_test.cpp
        tests/sdl_platform_failure_test.cpp
        tests/der_validity_test.cpp)
    target_compile_features(retroppengine-tests PRIVATE cxx_std_20)
    # tests/ for test-only helpers (manual_clock.h); the repo root so vm_machine_test
    # can include the internal "src/vm/sameboy_machine.h" backend header (the engine's
    # first internal-only header — not part of include/retropp/).
    target_include_directories(retroppengine-tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/tests
        ${CMAKE_CURRENT_SOURCE_DIR})
    # image_test.cpp reads the committed PNG fixtures + the shipped demo asset from the source
    # tree (headless, pure CPU).
    if(ANDROID)
        # On Android the fixtures ride in the APK's assets and tests/android_main.cpp unpacks them into the
        # app's data directory before the first case; the two roots below name where they land.
        target_sources(retroppengine-tests PRIVATE tests/android_main.cpp)
        target_compile_definitions(retroppengine-tests PRIVATE
            RETROPP_FIXTURES_DIR="/data/data/org.retropp.tests/unpacked/tests/fixtures"
            RETROPP_ASSETS_DIR="/data/data/org.retropp.tests/unpacked/examples/assets")
        set(_retropp_test_apk_assets "${CMAKE_BINARY_DIR}/android/retroppengine-tests/assets")
        add_custom_command(TARGET retroppengine-tests POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures" "${_retropp_test_apk_assets}/tests/fixtures"
            COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different
                    "${CMAKE_CURRENT_SOURCE_DIR}/examples/assets" "${_retropp_test_apk_assets}/examples/assets"
            COMMENT "Copying the test fixtures into retroppengine-tests' APK assets"
            VERBATIM)
    elseif(IOS)
        # On iOS the fixtures ride inside the test program's bundle, which SDL makes the working directory before
        # main, so the two roots are relative to it.
        target_compile_definitions(retroppengine-tests PRIVATE
            RETROPP_FIXTURES_DIR="tests/fixtures"
            RETROPP_ASSETS_DIR="examples/assets")
        add_custom_command(TARGET retroppengine-tests POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
                    "$<TARGET_BUNDLE_DIR:retroppengine-tests>/tests/fixtures"
            COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different "${CMAKE_CURRENT_SOURCE_DIR}/examples/assets"
                    "$<TARGET_BUNDLE_DIR:retroppengine-tests>/examples/assets"
            COMMENT "Copying the test fixtures into retroppengine-tests' app bundle"
            VERBATIM)
    else()
        target_compile_definitions(retroppengine-tests PRIVATE
            RETROPP_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
            RETROPP_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/examples/assets")
    endif()
    # Which stack the TLS cases exercise here, named in the configure log so a job says what it ran
    # against rather than only that it passed.
    message(STATUS "TLS stack: ${RETROPP_TLS_STACK}")
    # Link the NAMESPACED aliases exactly as a mode-3 consumer would. This test
    # executable IS the in-tree consumer fixture for the link surface: it proves
    # both retropp::engine and retropp::testkit resolve as aliases and link cleanly.
    # The two Snaggletooth assemblers, for snaggletooth_link_test: it authors a
    # cartridge from 65816 source, runs it on a snaggletooth::Snes, and assembles a
    # line of SPC700. Both reach the core and the shared assembler through their own
    # PUBLIC links, so naming them here is the whole of what the suite needs.
    target_link_libraries(retroppengine-tests PRIVATE
        retropp::engine
        retropp::testkit
        retropp-registry-linkage-fixture
        snaggletooth_cpu65816
        snaggletooth_spc700)
    # gtest's own main on the desktop; on Android tests/android_main.cpp is the program's main.
    if(ANDROID)
        target_link_libraries(retroppengine-tests PRIVATE GTest::gtest)
    else()
        target_link_libraries(retroppengine-tests PRIVATE GTest::gtest_main)
    endif()
    # custom_stage_test drives the probe shader's generated packer DIRECTLY (device-free) — it has no
    # registerPostProcessStage(...) call for the scan to discover — so its shader is declared explicitly
    # here (the EXTRA-path arg), compiled + reflected so pack_effect_probe_frag + the .offset/.strength
    # fields exist for the packer test, independent of whether the example demos are built.
    # custom_emission_test's device-free registry round-trip reads the table for the two emission probes by
    # PATH with no registration call of its own; declared here (the EXTRA-path arg) so they are compiled +
    # registered regardless of whether the device tests run. emission_probe carries an emission() body (its
    # extract variant); emission_probe_nobody carries the declaration only (the stock-brightpass default).
    # emission_layer_probe is the Layer-scope consumer (its sprite variant reads the art-brightpass field back
    # through sampleEmission); emission_layer_probe_plain is its non-emission control (art, no halo).
    # custom_history_test's device-free registry round-trip reads the history probes by PATH with no
    # registration call of its own; declared here (the EXTRA-path arg), the seven are compiled and registered
    # whether or not the device tests run. history_probe retains its own output, history_probe_input carries a
    # history() body retaining its source, history_emission_probe declares both emission and history, and
    # history_additive_probe declares both additive and history. history_span_probe writes historySpan() beside
    # what it retained, history_span_additive_probe adds historySpan() as an additive stage, and
    # history_span_emission_probe returns historySpan() from its emission() body.
    # sprite_region_custom_test drives recolor_probe's generated packer directly (device-free), and
    # emission_below_gain_probe is a lens stage whose emission() body reads one of its own parameters.
    retropp_autocompile_shaders(retroppengine-tests
        tests/shaders/effect_probe.frag.hlsl
        tests/shaders/emission_probe.frag.hlsl
        tests/shaders/emission_probe_nobody.frag.hlsl
        tests/shaders/emission_below_probe.frag.hlsl
        tests/shaders/emission_below_probe_nobody.frag.hlsl
        tests/shaders/emission_layer_probe.frag.hlsl
        tests/shaders/emission_layer_probe_plain.frag.hlsl
        tests/shaders/history_probe.frag.hlsl
        tests/shaders/history_probe_input.frag.hlsl
        tests/shaders/history_emission_probe.frag.hlsl
        tests/shaders/history_additive_probe.frag.hlsl
        tests/shaders/history_span_probe.frag.hlsl
        tests/shaders/history_span_additive_probe.frag.hlsl
        tests/shaders/history_span_emission_probe.frag.hlsl
        tests/shaders/recolor_probe.frag.hlsl
        tests/shaders/emission_below_gain_probe.frag.hlsl)
    # The region-batching equivalence twins (tests/shaders/additive_glow{,_plain}.frag.hlsl) need no entry
    # here — they carry registerPostProcessStage("…") calls in golden_readback_test.cpp, which the call scan
    # discovers and compiles (the DECLARED twin additionally emits its batched variant from its pragma).

    include(GoogleTest)
    # Discovery runs the test binary on the build machine, so it runs only where the build machine can run what
    # it built; an Android build registers its cases as two rows that run the program on the connected device,
    # split where CI's steps split them, and an iOS build registers none (retropp_add_program_test).
    if(CMAKE_CROSSCOMPILING)
        retropp_add_program_test(NAME retroppengine-tests.Sweep TARGET retroppengine-tests
            ARGS --gtest_filter=-NetTlsTrustRoots*
                 --gtest_output=xml:/data/data/org.retropp.tests/results/sweep.xml
            FORWARD_ENV RETROPP_CAPTURE_GOLDEN)
        retropp_add_program_test(NAME retroppengine-tests.NetTlsTrustRoots TARGET retroppengine-tests
            ARGS --gtest_filter=NetTlsTrustRoots*
                 --gtest_output=xml:/data/data/org.retropp.tests/results/trust-roots.xml
            FORWARD_ENV RETROPP_CAPTURE_GOLDEN)
    else()
        gtest_discover_tests(retroppengine-tests)
    endif()
    # The test program's APK carries its version and its icon, read on the build machine from the built APK
    # (tests/apk_badging.cmake).
    if(ANDROID)
        add_test(NAME ProgramIcon.ApkCarriesVersionAndIcon
                 COMMAND ${CMAKE_COMMAND}
                         -DAAPT2=${RETROPP_ANDROID_AAPT2}
                         -DAPK=${CMAKE_BINARY_DIR}/android/retroppengine-tests.apk
                         -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/apk_badging.cmake)
        # The test program's APK carries its named icons — the launch activity, an alias per icon and each icon's
        # resources — and hello_world's, a program that declares none, carries no alias (tests/apk_aliases.cmake).
        set(_retropp_plain_apk "")
        if(RETROPP_BUILD_EXAMPLES)
            set(_retropp_plain_apk "-DPLAIN_APK=${CMAKE_BINARY_DIR}/android/retropp-hello-world.apk")
        endif()
        add_test(NAME ProgramIcon.ApkCarriesTheNamedIcons
                 COMMAND ${CMAKE_COMMAND}
                         -DAAPT2=${RETROPP_ANDROID_AAPT2}
                         -DAPK=${CMAKE_BINARY_DIR}/android/retroppengine-tests.apk
                         ${_retropp_plain_apk}
                         -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/apk_aliases.cmake)
    endif()
    # The test program's app bundle carries its version and its home-screen icon, read on the build machine from the
    # built bundle (tests/bundle_plist.cmake).
    if(IOS)
        add_test(NAME ProgramIcon.BundleCarriesVersionAndIcon
                 COMMAND ${CMAKE_COMMAND}
                         -DPLUTIL=${RETROPP_IOS_PLUTIL}
                         -DBUNDLE=$<TARGET_BUNDLE_DIR:retroppengine-tests>
                         -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/bundle_plist.cmake)
        # The test program's app bundle carries its named icons — their renditions and their CFBundleAlternateIcons
        # entries — and hello_world's, a program that declares none, names none (tests/bundle_alternate_icons.cmake).
        set(_retropp_plain_bundle "")
        if(RETROPP_BUILD_EXAMPLES)
            set(_retropp_plain_bundle "-DPLAIN_BUNDLE=$<TARGET_BUNDLE_DIR:retropp-hello-world>")
        endif()
        add_test(NAME ProgramIcon.BundleCarriesTheNamedIcons
                 COMMAND ${CMAKE_COMMAND}
                         -DPLUTIL=${RETROPP_IOS_PLUTIL}
                         -DBUNDLE=$<TARGET_BUNDLE_DIR:retroppengine-tests>
                         ${_retropp_plain_bundle}
                         -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/bundle_alternate_icons.cmake)
    endif()

    # Shader lint (device-free, every platform): no dynamically-indexed StructuredBuffer in engine HLSL.
    # SDL's D3D12 backend leaves StructureByteStride 0, which AMD uses to index a StructuredBuffer — a
    # dynamic index collapses to element 0 on AMD (only the first record reads). ByteAddressBuffer + Load4
    # is stride-independent. This gate catches the class at CI time on any machine — no AMD GPU needed.
    add_test(NAME shader_lint_no_structured_buffer
             COMMAND ${CMAKE_COMMAND}
                     -DSHADER_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/shaders
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/shader_lint.cmake)

    # The icon scaler reads a PNG and an ICNS file alike (device-free, every platform; tests/iconscale.cmake). The
    # scaler is the one a rendition runs — built in this tree, or for the build machine in a cross build — and the
    # test program depends on it, so the build that makes the program makes the scaler. The first item
    # retropp_iconscale answers as the dependency is the scaler's target.
    retropp_iconscale(_retropp_test_iconscale _retropp_test_iconscale_dep)
    list(GET _retropp_test_iconscale_dep 0 _retropp_test_iconscale_target)
    add_dependencies(retroppengine-tests ${_retropp_test_iconscale_target})
    add_test(NAME iconscale_renditions
             COMMAND ${CMAKE_COMMAND}
                     -DICONSCALE=${_retropp_test_iconscale}
                     -DFIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/icon
                     -DWORK=${CMAKE_CURRENT_BINARY_DIR}/tests/iconscale
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/iconscale.cmake)

    # A program's version read as its code and its short form (device-free, every platform).
    add_test(NAME program_version_code
             COMMAND ${CMAKE_COMMAND}
                     -DMODULE=${CMAKE_CURRENT_SOURCE_DIR}/cmake/RetroppProgramVersion.cmake
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/program_version.cmake)

    # The names of a program's built-in icons read from their files, and the names refused (device-free, every
    # platform).
    add_test(NAME alternate_icon_names
             COMMAND ${CMAKE_COMMAND}
                     -DMODULE=${CMAKE_CURRENT_SOURCE_DIR}/cmake/RetroppAlternateIcons.cmake
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/alternate_icon_names.cmake)

    # ── The transport's linkage measurement (device-free, every platform) ────────────
    # The transport is its own static library, so a game that never names it links no socket. That is a
    # property of the link, and this measures it: net_linkage_control names only the platform's version
    # string, retroppengine-tests names the seam, and the transport's symbols must be in the second and
    # absent from the first. A control in the tests block rather than an example, because the examples
    # are behind an option and a control that can silently not exist measures nothing.
    add_executable(net_linkage_control tests/net_linkage_control.cpp)
    target_compile_features(net_linkage_control PRIVATE cxx_std_20)
    target_link_libraries(net_linkage_control PRIVATE retropp::engine)
    retropp_set_warnings(net_linkage_control)

    # What a binary records about the transport is read out of the image's own strings, on every
    # platform. The cost of an OS library a binary never calls is a recorded dependency — a load command,
    # a DT_NEEDED entry, an import table entry — and none of those is a symbol, so the library's name is
    # the claim and a symbol reader would pass while the cost stayed. Which names to look for differs,
    # and the probe that proves the read happened with them. Resolved at configure time — a measurement
    # this unit exists to make is never answered with a skip.
    if(MSVC)
        # The seam's own symbols are not among the needles here: a Release PE keeps no symbol table, so
        # the imported libraries are the whole of what the image says. kernel32 is in every PE, which is
        # what proves the read happened.
        set(_retropp_net_symbols "ws2_32.dll,secur32.dll")
        set(_retropp_net_probe kernel32.dll)
    elseif(APPLE)
        set(_retropp_net_symbols "connectstream,security.framework")
        set(_retropp_net_probe retropp)
    elseif(ANDROID)
        # The programs are stripped on Android, so no symbol of the seam's is in the image; the sockets are
        # in libc, and the image's import table keeps the name of each libc function it calls. getsockopt is
        # called by the socket file alone. The TLS seam calls the provider through the JVM, and the class name
        # it looks the engine up by is in the image's strings only when that file was linked.
        set(_retropp_net_symbols "getsockopt,javax/net/ssl/sslengine")
        set(_retropp_net_probe retropp)
    else()
        set(_retropp_net_symbols "connectstream,libssl")
        set(_retropp_net_probe retropp)
    endif()

    add_test(NAME net_linkage_no_transport_symbols
             COMMAND ${CMAKE_COMMAND}
                     -DREFERENCING=$<TARGET_FILE:retroppengine-tests>
                     -DCONTROL=$<TARGET_FILE:net_linkage_control>
                     -DSYMBOL=${_retropp_net_symbols}
                     -DPROBE=${_retropp_net_probe}
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/net_linkage.cmake)

    # A program that dials a plain stream and binds a datagram socket, and names no TLS. It carries the
    # sockets and records no TLS library: TLS is an argument a game passes, and a binary pays for it when
    # its code does.
    add_executable(net_linkage_plain_stream tests/net_linkage_plain_stream.cpp)
    target_compile_features(net_linkage_plain_stream PRIVATE cxx_std_20)
    target_link_libraries(net_linkage_plain_stream PRIVATE retropp::engine)
    retropp_set_warnings(net_linkage_plain_stream)

    if(MSVC)
        set(_retropp_net_socket_needle "ws2_32.dll")
        set(_retropp_net_tls_needle "secur32.dll")
    elseif(APPLE)
        set(_retropp_net_socket_needle "connectstream")
        set(_retropp_net_tls_needle "security.framework")
    elseif(ANDROID)
        set(_retropp_net_socket_needle "getsockopt")
        set(_retropp_net_tls_needle "javax/net/ssl/sslengine")
    else()
        set(_retropp_net_socket_needle "connectstream")
        set(_retropp_net_tls_needle "libssl")
    endif()

    add_test(NAME net_linkage_plain_stream_has_the_sockets
             COMMAND ${CMAKE_COMMAND}
                     -DREFERENCING=$<TARGET_FILE:net_linkage_plain_stream>
                     -DCONTROL=$<TARGET_FILE:net_linkage_control>
                     -DSYMBOL=${_retropp_net_socket_needle}
                     -DPROBE=${_retropp_net_probe}
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/net_linkage.cmake)
    add_test(NAME net_linkage_plain_stream_has_no_tls
             COMMAND ${CMAKE_COMMAND}
                     -DREFERENCING=$<TARGET_FILE:retroppengine-tests>
                     -DCONTROL=$<TARGET_FILE:net_linkage_plain_stream>
                     -DSYMBOL=${_retropp_net_tls_needle}
                     -DPROBE=${_retropp_net_probe}
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/net_linkage.cmake)

    # The same program carries no link: a link and its thread are in the test binary, which names them, and
    # not in a program that opens streams alone. The needle is the name the compiler records for the type of
    # the link's wake socket, which only link.cpp makes — written once per ABI, since the two record it
    # differently.
    if(MSVC)
        set(_retropp_net_link_needle "waker@detail@net@retropp")
    else()
        set(_retropp_net_link_needle "retropp3net6detail5waker")
    endif()
    add_test(NAME net_linkage_plain_stream_has_no_link
             COMMAND ${CMAKE_COMMAND}
                     -DREFERENCING=$<TARGET_FILE:retroppengine-tests>
                     -DCONTROL=$<TARGET_FILE:net_linkage_plain_stream>
                     -DSYMBOL=${_retropp_net_link_needle}
                     -DPROBE=${_retropp_net_probe}
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/net_linkage.cmake)

    # ── The cores' linkage measurement (device-free, every platform) ─────────────────
    # A Vm constructor resolves its platform's core where the game writes it, so a binary carries the
    # cores its own code names and no other. Three controls, built and read, never run: a pre-bound Game
    # Boy Color machine, the same machine from its platform value, and a machine for a platform with no
    # core. The needle is a literal only the Game Boy core holds; the probe is the transport guard's.
    add_executable(vm_linkage_prebound_gameboy tests/vm_linkage_prebound_gameboy.cpp)
    target_compile_features(vm_linkage_prebound_gameboy PRIVATE cxx_std_20)
    target_link_libraries(vm_linkage_prebound_gameboy PRIVATE retropp::engine)
    retropp_set_warnings(vm_linkage_prebound_gameboy)

    add_executable(vm_linkage_raw_gameboy tests/vm_linkage_raw_gameboy.cpp)
    target_compile_features(vm_linkage_raw_gameboy PRIVATE cxx_std_20)
    target_link_libraries(vm_linkage_raw_gameboy PRIVATE retropp::engine)
    retropp_set_warnings(vm_linkage_raw_gameboy)

    add_executable(vm_linkage_unbuilt_platform tests/vm_linkage_unbuilt_platform.cpp)
    target_compile_features(vm_linkage_unbuilt_platform PRIVATE cxx_std_20)
    target_link_libraries(vm_linkage_unbuilt_platform PRIVATE retropp::engine)
    retropp_set_warnings(vm_linkage_unbuilt_platform)

    set(_retropp_vm_gameboy_needle "game boy routine arena exhausted")

    add_test(NAME vm_linkage_prebound_carries_its_core
             COMMAND ${CMAKE_COMMAND}
                     -DREFERENCING=$<TARGET_FILE:vm_linkage_prebound_gameboy>
                     -DCONTROL=$<TARGET_FILE:net_linkage_control>
                     "-DNEEDLE=${_retropp_vm_gameboy_needle}"
                     -DPROBE=${_retropp_net_probe}
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/vm_linkage.cmake)

    add_test(NAME vm_linkage_raw_form_carries_its_core
             COMMAND ${CMAKE_COMMAND}
                     -DREFERENCING=$<TARGET_FILE:vm_linkage_raw_gameboy>
                     -DCONTROL=$<TARGET_FILE:net_linkage_control>
                     "-DNEEDLE=${_retropp_vm_gameboy_needle}"
                     -DPROBE=${_retropp_net_probe}
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/vm_linkage.cmake)

    add_test(NAME vm_linkage_unbuilt_platform_carries_no_core
             COMMAND ${CMAKE_COMMAND}
                     -DREFERENCING=$<TARGET_FILE:vm_linkage_raw_gameboy>
                     -DCONTROL=$<TARGET_FILE:vm_linkage_unbuilt_platform>
                     "-DNEEDLE=${_retropp_vm_gameboy_needle}"
                     -DPROBE=${_retropp_net_probe}
                     -DCONFIG=$<CONFIG>
                     -DFOLDED_CONTROL=ON
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/vm_linkage.cmake)
    set_tests_properties(vm_linkage_unbuilt_platform_carries_no_core
                         PROPERTIES SKIP_REGULAR_EXPRESSION "vm linkage SKIPPED")

    # The SNES core's linkage (D2). The needle is a literal only the SNES core holds — the substring of
    # SnesBackend::placeRoutine's throw — present in a binary exactly when snes_backend.o (and thus
    # Snaggletooth) is linked. Each row references a pre-bound machine, so it names one core and is exact
    # at every optimization level; no folded-control config is needed.
    add_executable(vm_linkage_prebound_snes tests/vm_linkage_prebound_snes.cpp)
    target_compile_features(vm_linkage_prebound_snes PRIVATE cxx_std_20)
    target_link_libraries(vm_linkage_prebound_snes PRIVATE retropp::engine)
    retropp_set_warnings(vm_linkage_prebound_snes)

    add_executable(vm_linkage_raw_snes tests/vm_linkage_raw_snes.cpp)
    target_compile_features(vm_linkage_raw_snes PRIVATE cxx_std_20)
    target_link_libraries(vm_linkage_raw_snes PRIVATE retropp::engine)
    retropp_set_warnings(vm_linkage_raw_snes)

    set(_retropp_vm_snes_needle "this vm already holds an image the engine wrote for its routines")

    add_test(NAME vm_linkage_prebound_snes_carries_its_core
             COMMAND ${CMAKE_COMMAND}
                     -DREFERENCING=$<TARGET_FILE:vm_linkage_prebound_snes>
                     -DCONTROL=$<TARGET_FILE:net_linkage_control>
                     "-DNEEDLE=${_retropp_vm_snes_needle}"
                     -DPROBE=${_retropp_net_probe}
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/vm_linkage.cmake)

    add_test(NAME vm_linkage_raw_snes_carries_its_core
             COMMAND ${CMAKE_COMMAND}
                     -DREFERENCING=$<TARGET_FILE:vm_linkage_raw_snes>
                     -DCONTROL=$<TARGET_FILE:net_linkage_control>
                     "-DNEEDLE=${_retropp_vm_snes_needle}"
                     -DPROBE=${_retropp_net_probe}
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/vm_linkage.cmake)

    # A Game Boy binary carries no Snaggletooth: the SNES needle is in a SNES binary and not in a GB one.
    add_test(NAME vm_linkage_gameboy_carries_no_snaggletooth
             COMMAND ${CMAKE_COMMAND}
                     -DREFERENCING=$<TARGET_FILE:vm_linkage_prebound_snes>
                     -DCONTROL=$<TARGET_FILE:vm_linkage_prebound_gameboy>
                     "-DNEEDLE=${_retropp_vm_snes_needle}"
                     -DPROBE=${_retropp_net_probe}
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/vm_linkage.cmake)

    # A SNES binary carries no SameBoy: the Game Boy needle is in a GB binary and not in a SNES one.
    add_test(NAME vm_linkage_snes_carries_no_sameboy
             COMMAND ${CMAKE_COMMAND}
                     -DREFERENCING=$<TARGET_FILE:vm_linkage_prebound_gameboy>
                     -DCONTROL=$<TARGET_FILE:vm_linkage_prebound_snes>
                     "-DNEEDLE=${_retropp_vm_gameboy_needle}"
                     -DPROBE=${_retropp_net_probe}
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/vm_linkage.cmake)

    # ── A voice is a compile-time literal ─────────────────────────────────────────────────────────────
    # Three object libraries the normal build never makes (EXCLUDE_FROM_ALL); each ctest row below builds
    # one and asserts the outcome (tests/compile_outcome.cmake). A voice past the count and a voice from a
    # runtime value must not compile; voice seven is the control that proves the harness compiles a
    # well-formed voice, so a negative failing for another reason is caught.
    foreach(_case voice_past_the_count voice_runtime_value voice_seven)
        add_library(compile_${_case} OBJECT EXCLUDE_FROM_ALL tests/compile_fail/${_case}.cpp)
        target_compile_features(compile_${_case} PRIVATE cxx_std_20)
        target_link_libraries(compile_${_case} PRIVATE retropp::engine)
        retropp_set_warnings(compile_${_case})
    endforeach()

    # The consteval refusal's wording differs by compiler: Clang and clang-cl say the call "is not a
    # constant expression"; GCC names the inner call instead — "call to non-'constexpr' function". The
    # needle is a regex over both, so a failure for any other reason still fails the row.
    set(_retropp_consteval_diagnostic "constant expression|call to non-.*constexpr.* function")
    add_test(NAME VoiceLiteral.PastTheCountDoesNotCompile
             COMMAND ${CMAKE_COMMAND} -DBINARY_DIR=${CMAKE_BINARY_DIR}
                     -DTARGET=compile_voice_past_the_count -DCONFIG=$<CONFIG>
                     -DEXPECT=fails "-DDIAGNOSTIC=${_retropp_consteval_diagnostic}"
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/compile_outcome.cmake)
    add_test(NAME VoiceLiteral.ARuntimeValueDoesNotCompile
             COMMAND ${CMAKE_COMMAND} -DBINARY_DIR=${CMAKE_BINARY_DIR}
                     -DTARGET=compile_voice_runtime_value -DCONFIG=$<CONFIG>
                     -DEXPECT=fails "-DDIAGNOSTIC=${_retropp_consteval_diagnostic}"
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/compile_outcome.cmake)
    add_test(NAME VoiceLiteral.ASevenCompiles
             COMMAND ${CMAKE_COMMAND} -DBINARY_DIR=${CMAKE_BINARY_DIR}
                     -DTARGET=compile_voice_seven -DCONFIG=$<CONFIG>
                     -DEXPECT=builds
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/compile_outcome.cmake)
    # One build tree, so the three never run two concurrent builds in it at once.
    set_tests_properties(VoiceLiteral.PastTheCountDoesNotCompile
                         VoiceLiteral.ARuntimeValueDoesNotCompile
                         VoiceLiteral.ASevenCompiles
                         PROPERTIES RESOURCE_LOCK retropp_build_tree)

    # ── A worker pool's job is checked as the program compiles ────────────────────────────────────────
    # The same harness: three jobs submit() refuses — a mutable lambda, one past kJobBytes, one with a
    # destructor — and a lambda capturing by reference as the control. Each needle is a phrase of the
    # refusal's own message, so a case that fails to build for another reason fails its row.
    foreach(_case job_mutable job_past_the_storage job_with_a_destructor job_capturing_references)
        add_library(compile_${_case} OBJECT EXCLUDE_FROM_ALL tests/compile_fail/${_case}.cpp)
        target_compile_features(compile_${_case} PRIVATE cxx_std_20)
        target_link_libraries(compile_${_case} PRIVATE retropp::engine)
        retropp_set_warnings(compile_${_case})
    endforeach()

    add_test(NAME WorkerPoolJob.AMutableJobDoesNotCompile
             COMMAND ${CMAKE_COMMAND} -DBINARY_DIR=${CMAKE_BINARY_DIR}
                     -DTARGET=compile_job_mutable -DCONFIG=$<CONFIG>
                     -DEXPECT=fails "-DDIAGNOSTIC=a mutable lambda does not qualify"
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/compile_outcome.cmake)
    add_test(NAME WorkerPoolJob.AJobPastTheStorageDoesNotCompile
             COMMAND ${CMAKE_COMMAND} -DBINARY_DIR=${CMAKE_BINARY_DIR}
                     -DTARGET=compile_job_past_the_storage -DCONFIG=$<CONFIG>
                     -DEXPECT=fails "-DDIAGNOSTIC=holds more than kJobBytes"
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/compile_outcome.cmake)
    add_test(NAME WorkerPoolJob.AJobWithADestructorDoesNotCompile
             COMMAND ${CMAKE_COMMAND} -DBINARY_DIR=${CMAKE_BINARY_DIR}
                     -DTARGET=compile_job_with_a_destructor -DCONFIG=$<CONFIG>
                     -DEXPECT=fails "-DDIAGNOSTIC=must be trivially destructible"
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/compile_outcome.cmake)
    add_test(NAME WorkerPoolJob.AJobCapturingReferencesCompiles
             COMMAND ${CMAKE_COMMAND} -DBINARY_DIR=${CMAKE_BINARY_DIR}
                     -DTARGET=compile_job_capturing_references -DCONFIG=$<CONFIG>
                     -DEXPECT=builds
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/compile_outcome.cmake)
    set_tests_properties(WorkerPoolJob.AMutableJobDoesNotCompile
                         WorkerPoolJob.AJobPastTheStorageDoesNotCompile
                         WorkerPoolJob.AJobWithADestructorDoesNotCompile
                         WorkerPoolJob.AJobCapturingReferencesCompiles
                         PROPERTIES RESOURCE_LOCK retropp_build_tree)

    # A warm pool allocates nothing on the thread that submits and collects. Its own program, because
    # it replaces the global operator new and operator delete to count each thread's allocations.
    retropp_add_program(worker_pool_allocation PACKAGE org.retropp.tests.worker_pool_allocation
                        LABEL "Worker pool allocation" SOURCES tests/worker_pool_allocation.cpp)
    target_compile_features(worker_pool_allocation PRIVATE cxx_std_20)
    target_include_directories(worker_pool_allocation PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
    target_link_libraries(worker_pool_allocation PRIVATE retropp::engine)
    retropp_set_warnings(worker_pool_allocation)
    retropp_add_program_test(NAME WorkerPoolAllocation.AWarmPoolAllocatesNothing TARGET worker_pool_allocation)
endif()

# ── Runnable example hosts (mode 1 only by default) ──────────────────────────────
# The example hosts are the manual runtime checks for the live platform path (open a
# window, composite real draw state, route real input). They are built — so their use of
# the live SdlPlatform/Renderer compiles and links on every CI platform — but never run
# in CI, which has no display. Off for consumers (built only when the engine is top-level). The option
# itself is declared up beside the SDL configuration, which reads it.
if(RETROPP_BUILD_EXAMPLES)
    # Every example binary lands under build/examples/ — the flat demos directly, the
    # retropp_add_example demos in their own build/examples/<name>_demo/ subdir (the helper sets that
    # explicit per-target dir, which overrides this directory default). Scoped to this block.
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/examples")
    # The beach scene: the per-layer screen-space-effect showcase — a wavy ocean that
    # waves while the sky/sand stay still, beating over a rock split across the ocean's z. Hand-built
    # tiles, no asset files.
    add_executable(retropp-beach-demo examples/beach_demo.cpp)
    target_compile_features(retropp-beach-demo PRIVATE cxx_std_20)
    target_link_libraries(retropp-beach-demo PRIVATE retropp::engine)
    retropp_set_warnings(retropp-beach-demo)

    # All demos that load runtime assets share ONE copy of examples/assets next to the built binaries.
    # Independent per-demo POST_BUILD copies to the same destination race under parallel builds
    # (cmake -E copy_directory is not atomic). One
    # custom target copies exactly once; every asset-using demo depends on it (below). The destination
    # rides a built demo's output dir via $<TARGET_FILE_DIR:...>, so it stays correct on multi-config
    # generators (VS: build/<Config>/) and single-config (Ninja: build/) alike.
    add_custom_target(retropp-demo-assets
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/examples/assets"
                "$<TARGET_FILE_DIR:retropp-beach-demo>/assets"
        COMMENT "Copying demo assets next to the demo binaries (shared, once)")

    # The transform showcase: a Mode-7-style checkerboard floor that rotates + recedes
    # under one per-pixel projective transform, with the footprint edge policy (Blank/Stretch) on the
    # rotated corners, a scale pulse, a translucent wavy haze, and a day/night frame modifier — every
    # tile-path transform feature in one scene. Hand-built tiles, no asset files.
    add_executable(retropp-transform-demo examples/transform_demo.cpp)
    target_compile_features(retropp-transform-demo PRIVATE cxx_std_20)
    target_link_libraries(retropp-transform-demo PRIVATE retropp::engine)
    retropp_set_warnings(retropp-transform-demo)

    # The sprite transform capstone: a 16×16 arrow spinning about its own center under a
    # per-sprite projective transform (scale pulse / perspective / flip toggles), plus three arrows
    # orbiting together on a rotating ride layer — proving DrawLayer::transform reaches the sprite path.
    # Hand-built sprite + background, no asset files.
    add_executable(retropp-sprite-transform-demo examples/sprite_transform_demo.cpp)
    target_compile_features(retropp-sprite-transform-demo PRIVATE cxx_std_20)
    target_link_libraries(retropp-sprite-transform-demo PRIVATE retropp::engine)
    retropp_set_warnings(retropp-sprite-transform-demo)

    # The layer transparency showcase: a real indexed PNG uploaded twice (opaque + with
    # an index-hole) over two scrolling layers. Loads examples/assets/demo_tiles.png at runtime, so the
    # assets dir is copied next to the binary after each build (found via SDL_GetBasePath()).
    add_executable(retropp-layer-transparency-demo examples/layer_transparency_demo.cpp)
    target_compile_features(retropp-layer-transparency-demo PRIVATE cxx_std_20)
    target_link_libraries(retropp-layer-transparency-demo PRIVATE retropp::engine)
    retropp_set_warnings(retropp-layer-transparency-demo)
    add_dependencies(retropp-layer-transparency-demo retropp-demo-assets)

    # The tilemap-import showcase: ONE map drawn from TWO image atlases mixed together — a
    # font sheet + a menu-border sheet — selected per-cell. Loads tilemap_demo_{font,menu}.png +
    # the 16-bit tilemap_demo_map.png at runtime (copied next to the binary), builds a TileCatalog whose
    # menu border is the flip-irreducible minimum (corner+h-edge+v-edge+fill), and renders "HELLO/WORLD"
    # framed by the menu — the multi-atlas headline. Static image.
    add_executable(retropp-tilemap-demo examples/tilemap_demo.cpp)
    target_compile_features(retropp-tilemap-demo PRIVATE cxx_std_20)
    target_link_libraries(retropp-tilemap-demo PRIVATE retropp::engine)
    retropp_set_warnings(retropp-tilemap-demo)
    add_dependencies(retropp-tilemap-demo retropp-demo-assets)

    # The asset-embed-policy showcase: the same HELLO/WORLD-in-a-menu scene, but the map +
    # font are baked into the binary and only the menu ships beside it — and this target declares NONE of
    # that. The policy lives entirely in asset_embed_demo.cpp's loadAtlas/loadMapPng calls; the engine's
    # auto-applied scan (retropp_finalize_assets) bakes the Embed ones and copies the LoadFromPath menu.
    # No retropp_autoembed_assets() call, no copy rule — the point of the feature.
    add_executable(retropp-asset-embed-demo examples/asset_embed_demo.cpp)
    target_compile_features(retropp-asset-embed-demo PRIVATE cxx_std_20)
    target_link_libraries(retropp-asset-embed-demo PRIVATE retropp::engine)
    retropp_set_warnings(retropp-asset-embed-demo)
    # Its own output dir so the shared retropp-demo-assets pile (build/assets/, for the other demos) is
    # NOT beside this binary. The point of this demo is that ONLY its LoadFromPath asset rides along; the
    # auto-copy places that one menu here, the two embedded assets live in the binary, nothing else.
    set_target_properties(retropp-asset-embed-demo PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/examples/asset_embed_demo")

    # The atlas-load showcase: loadAtlases committed numbered indexed PNGs and walks the
    # whole ingestion matrix — every arrangement × both content kinds × all 8 read orders — drawing
    # the source grid above and the carved slots (in slot order) below. Loads the atlas_*.png assets at
    # runtime, so the assets dir is copied next to the binary (found via SDL_GetBasePath()).
    add_executable(retropp-atlas-load-demo examples/atlas_load_demo.cpp)
    target_compile_features(retropp-atlas-load-demo PRIVATE cxx_std_20)
    target_link_libraries(retropp-atlas-load-demo PRIVATE retropp::engine)
    retropp_set_warnings(retropp-atlas-load-demo)
    add_dependencies(retropp-atlas-load-demo retropp-demo-assets)

    # The atlas BASICS demo: the minimal, linear teaching companion to the exhaustive
    # atlas-load demo — loadAtlas one sheet, then place each carved manifest slot as a sprite, no
    # lookup tables. Loads the same atlas_*.png assets (copied next to the binary).
    add_executable(retropp-atlas-basics-demo examples/atlas_basics_demo.cpp)
    target_compile_features(retropp-atlas-basics-demo PRIVATE cxx_std_20)
    target_link_libraries(retropp-atlas-basics-demo PRIVATE retropp::engine)
    retropp_set_warnings(retropp-atlas-basics-demo)
    add_dependencies(retropp-atlas-basics-demo retropp-demo-assets)

    # The arbitrary-palette demo: live-GPU proof of the uncapped color pipeline — a
    # 1024-color palette + an R32_UINT atlas with indices past 255, rendered as one smooth drifting
    # rainbow. Built entirely in code (no asset). The flat-offset/index math is proven headlessly in
    # tests; this is the on-device proof CI can't run.
    add_executable(retropp-arbitrary-palette-demo examples/arbitrary_palette_demo.cpp)
    target_compile_features(retropp-arbitrary-palette-demo PRIVATE cxx_std_20)
    target_link_libraries(retropp-arbitrary-palette-demo PRIVATE retropp::engine)
    retropp_set_warnings(retropp-arbitrary-palette-demo)

    # The animation showcase: four DISTINCT animations — one per playback type (looping /
    # one-off / N-loop / palette-cycle-for-a-duration) — each driven by its own button (A / B / Up /
    # Down), each press play/pause/restarting the one it owns. Loads the atlas_grid_3x2.png sheet,
    # builds an Animation per type, holds a game-owned AnimationPlayer each, advances them on the sim
    # tick, and threads current() into draw state. Assets copied next to the binary.
    add_executable(retropp-animation-demo examples/animation_demo.cpp)
    target_compile_features(retropp-animation-demo PRIVATE cxx_std_20)
    target_link_libraries(retropp-animation-demo PRIVATE retropp::engine)
    retropp_set_warnings(retropp-animation-demo)
    add_dependencies(retropp-animation-demo retropp-demo-assets)

    # The value-animation showcase: two TweenPlayers drive EXISTING draw-state values over a
    # real committed PNG — a TweenPlayer<float> yoyos a layer's alpha (slow fade-to-reveal-and-back) and a
    # TweenPlayer<Vec3> ramps the frame's ColorModifier toward dusk and back. Proves the "animate any
    # draw-state value" thesis with no new effect. Loads demo_tiles.png (copied next to the binary).
    add_executable(retropp-tween-demo examples/tween_demo.cpp)
    target_compile_features(retropp-tween-demo PRIVATE cxx_std_20)
    target_link_libraries(retropp-tween-demo PRIVATE retropp::engine)
    retropp_set_warnings(retropp-tween-demo)
    add_dependencies(retropp-tween-demo retropp-demo-assets)

    # Pong: a small complete game on the engine — player paddle (Up/Down) vs a tracking AI, a bouncing
    # ball with paddle english, a tile-font scoreboard + dashed net, and a gentle point-scored
    # frame dim (Tween<float> → ColorModifier). All art hand-built in code; no asset files.
    add_executable(retropp-pong-demo examples/pong_demo.cpp)
    target_compile_features(retropp-pong-demo PRIVATE cxx_std_20)
    target_link_libraries(retropp-pong-demo PRIVATE retropp::engine)
    retropp_set_warnings(retropp-pong-demo)

    # Missile Command: a meatier arcade game in the GENESIS viewport (320×224) at a 60 Hz timing profile
    # (TimingProfile{TickPeriodNs::Hz60}). Enemy missiles with trails rain on 6 cities; a d-pad crosshair
    # aims a battery, A fires counter-missiles that detonate into transform-scaled circular blasts that
    # destroy (and chain) missiles. Tile backdrop + dynamic-count sprite layers; all art hand-built.
    add_executable(retropp-missile-command-demo examples/missile_command_demo.cpp)
    target_compile_features(retropp-missile-command-demo PRIVATE cxx_std_20)
    target_link_libraries(retropp-missile-command-demo PRIVATE retropp::engine)
    retropp_set_warnings(retropp-missile-command-demo)

    # Breakout: a brick-breaker in the NES viewport (256×240) at a 60 Hz timing profile. Paddle + a
    # bouncing ball with paddle "english" + a grid of per-row-colored bricks (a dynamic-count sprite
    # layer of the standing bricks); tile backdrop + HUD. All art hand-built; no asset files.
    add_executable(retropp-breakout-demo examples/breakout_demo.cpp)
    target_compile_features(retropp-breakout-demo PRIVATE cxx_std_20)
    target_link_libraries(retropp-breakout-demo PRIVATE retropp::engine)
    retropp_set_warnings(retropp-breakout-demo)

    # Tempest: a vector-tube shooter in the SNES viewport (256×224) at a 60 Hz timing profile. The whole
    # tube, claw, flippers, and bolts are drawn as LINES — 1×1 solid sprites stretched + rotated into thin
    # quads by Sprite::transform (the engine has no line primitive). Tile HUD; all art hand-built.
    add_executable(retropp-tempest-demo examples/tempest_demo.cpp)
    target_compile_features(retropp-tempest-demo PRIVATE cxx_std_20)
    target_link_libraries(retropp-tempest-demo PRIVATE retropp::engine)
    retropp_set_warnings(retropp-tempest-demo)

    # Centipede: a SPRITE + PALETTE showcase in the NES viewport (256×240) at 60 Hz. Hand-pixelled indexed
    # multi-color sprites (centipede/mushrooms/blaster/spider/scorpion) colored entirely via palette
    # SELECTION + animated CYCLING (rainbow march) + SWAP (per-wave recolor, poison). All art in code.
    add_executable(retropp-centipede-demo examples/centipede_demo.cpp)
    target_compile_features(retropp-centipede-demo PRIVATE cxx_std_20)
    target_link_libraries(retropp-centipede-demo PRIVATE retropp::engine)
    retropp_set_warnings(retropp-centipede-demo)

    # Space Invaders: a SPRITE + PALETTE demo via the ASSET-LOAD route (vs Centipede's embedded bytes).
    # Loads the committed indexed PNG examples/assets/space_invaders.png with Renderer::loadAtlas, slices
    # it into 8x8 sprite slots, and colors via palette selection (per-row alien colors). SNES, 60 Hz.
    # Loads the PNG at runtime, so it depends on the shared asset-copy target.
    add_executable(retropp-space-invaders-demo examples/space_invaders_demo.cpp)
    target_compile_features(retropp-space-invaders-demo PRIVATE cxx_std_20)
    target_link_libraries(retropp-space-invaders-demo PRIVATE retropp::engine)
    retropp_set_warnings(retropp-space-invaders-demo)
    add_dependencies(retropp-space-invaders-demo retropp-demo-assets)

    # Controller scrolling (docs/guide/getting-started.md): a window + a scrolling hand-built tile
    # background steered by the d-pad; also the canonical "retained" example (frame built once, only
    # scroll mutates). No asset files. Built on every CI platform so the getting-started source stays
    # guaranteed-compiling; never run in CI (no display).
    add_executable(retropp-controller-scrolling examples/controller_scrolling.cpp)
    target_compile_features(retropp-controller-scrolling PRIVATE cxx_std_20)
    target_link_libraries(retropp-controller-scrolling PRIVATE retropp::engine)
    retropp_set_warnings(retropp-controller-scrolling)

    # Hello, world! — the bare-minimum program: open a window and show "Hello, world!" (a committed
    # indexed PNG) as one centered sprite, loaded via loadAtlas (ContentKind::Single). Loads
    # examples/assets/hello_world.png at runtime by its logical path, which the asset scan copies beside
    # the binary and into the APK.
    retropp_add_program(retropp-hello-world PACKAGE org.retropp.examples.hello_world LABEL "Hello, world!"
                        SOURCES examples/hello_world.cpp)
    target_compile_features(retropp-hello-world PRIVATE cxx_std_20)
    target_link_libraries(retropp-hello-world PRIVATE retropp::engine)
    retropp_set_warnings(retropp-hello-world)

    # ── VM routines demo — hosting your own assembly on the VM, beside one the engine ships. A window
    # whose center shows a decimal byte rolled ~every 2 s by a real SM83 routine, with X switching
    # between the engine's divRng preset and the program's OWN xorshift
    # (assets/xorshift_rng.asm, registered through Vm::registerRoutine with a RoutineBinding and
    # seeded by writing its high-RAM cell). The build finds the literal path and bakes the assembled
    # bytes in, so nothing is read from disk at run time. The digit atlas is hand-built in code.
    # Built on every CI platform so the VM host + tile path keep compiling against the live engine;
    # never run in CI (no display).
    retropp_add_example(vm_routines)

    # The audio tone demo: constructs an AudioSystem (which owns a hidden VM), registers the
    # built-in gentle diagnostic tone driver, and plays it through a real SDL audio sink for a few
    # seconds — the de-risk that SameBoy's APU, the hardware-speed throttle, and the SDL sink align on
    # sample rate without artifacts. Dev-run only (audio playback), never run in CI. Uses only public
    # headers (retropp/audio_system.h + retropp/sdl_platform.h) — no VM type in sight.
    add_executable(retropp-audio-tone-demo examples/audio_tone_demo.cpp)
    target_compile_features(retropp-audio-tone-demo PRIVATE cxx_std_20)
    target_link_libraries(retropp-audio-tone-demo PRIVATE retropp::engine)
    retropp_set_warnings(retropp-audio-tone-demo)

    # The audio keyboard demo: a window of on-screen buttons (d-pad + A/B) that each play a
    # gentle triangle note through its OWN AudioSystem — hold several for a chord, showcasing many
    # independent audio systems mixed at once. Doubles as the EXHAUSTIVE audio embed/load proof:
    # tone_c/tone_d register Embed (baked into the binary at compile time by
    # retropp_autoembed_routines — their .asm never ships), tone_e/g/a/c2 register LoadFromPath (the
    # auto-copy places ONLY those four .asm beside the binary). Its OWN output dir keeps it off the shared
    # retropp-demo-assets pile, so the folder shows exactly the LoadFromPath set — the asset_embed_demo
    # pattern. Dev-run only; never run in CI. Public headers only — no VM type in sight.
    add_executable(retropp-audio-keyboard-demo examples/audio_keyboard_demo.cpp)
    target_compile_features(retropp-audio-keyboard-demo PRIVATE cxx_std_20)
    target_link_libraries(retropp-audio-keyboard-demo PRIVATE retropp::engine)
    retropp_set_warnings(retropp-audio-keyboard-demo)
    set_target_properties(retropp-audio-keyboard-demo PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/examples/audio_keyboard_demo")

    # The ripple demo, driving the BUILT-IN ripple: names the built-in kind (designated-init,
    # .kind = ScreenSpaceEffectKind::Ripple) rather than registering a fragment — no shader-gen, no
    # per-demo include dir. Loads the committed demo PNG.
    add_executable(retropp-ripple-demo examples/ripple_demo.cpp)
    target_compile_features(retropp-ripple-demo PRIVATE cxx_std_20)
    target_link_libraries(retropp-ripple-demo PRIVATE retropp::engine)
    retropp_set_warnings(retropp-ripple-demo)
    add_dependencies(retropp-ripple-demo retropp-demo-assets)

    # ── Custom shader-stage demo: three deliberately-useless consumer shaders ──
    # The custom-shader hook is for effects too weird to ever be engine built-ins. This demo registers
    # three of them BY PATH — registerPostProcessStage<T>("examples/shaders/*.frag.hlsl") — and writes no
    # build rule: retropp_autocompile_shaders scans the source for those .hlsl paths, compiles each to this
    # platform's bytecode, and registers it. (Also the CI signal that a consumer fragment generates on
    # SPIR-V + DXIL + MSL.)
    add_executable(retropp-custom-shader-demo examples/custom_shader_demo.cpp)
    target_compile_features(retropp-custom-shader-demo PRIVATE cxx_std_20)
    target_link_libraries(retropp-custom-shader-demo PRIVATE retropp::engine)
    retropp_set_warnings(retropp-custom-shader-demo)
    retropp_autocompile_shaders(retropp-custom-shader-demo)
    add_dependencies(retropp-custom-shader-demo retropp-demo-assets)

    # ── Region-confined effects: a focused single-idea example suite + a capstone ──
    # Each focused demo teaches exactly one concept; region_showcase combines them. All use BUILT-IN
    # effects today; retropp_autocompile_shaders is applied to each anyway, so any future region demo can
    # reference a custom shader by path with zero extra build wiring (a no-op when none is referenced).
    foreach(_demo region_shapes region_transform region_motion region_vertical_wave effect_stacking
                  region_ripple region_showcase)
        add_executable(retropp-${_demo}-demo examples/${_demo}_demo.cpp)
        target_compile_features(retropp-${_demo}-demo PRIVATE cxx_std_20)
        target_link_libraries(retropp-${_demo}-demo PRIVATE retropp::engine)
        retropp_set_warnings(retropp-${_demo}-demo)
        retropp_autocompile_shaders(retropp-${_demo}-demo)
    endforeach()

    # ── Bongusoid — an example using the one-line retropp_add_example helper + its own self-contained
    # directory (examples/bongusoid/, art under examples/bongusoid/assets/).
    # An Arkanoid-style brick-breaker on a 640×480 viewport, drawing from PNG-sliced sprites
    # (examples/bongusoid/assets/bongusoid_sprites.png, LoadFromPath → rides along) with the HUD font baked
    # in (examples/bongusoid/assets/bongusoid_font.png, Embed). No add_dependencies(retropp-demo-assets):
    # the helper's own-folder convention + the auto-finalizer place ONLY the LoadFromPath sprite sheet
    # beside the binary. Dev-run only; the live SdlPlatform/Renderer/loadAtlas/analog path is the CI signal.
    retropp_add_example(bongusoid)

    # ── Input probe — a live hand-verification host for the action-based input system: one block per
    # digital action (multi-source: keys, positional + printed-letter pad buttons, a trigger past its
    # threshold, stick clicks, a mouse button), a dot on the Move vector (stick + WASD/arrows/d-pad),
    # a throttle bar on the left trigger's axis, the active-device swatch, console edge prints, and a
    # rebind mode (F1 / F3 select a block, F2 captures the next press and binds it). In-code art only
    # (no assets).
    retropp_add_example(input_probe)

    # The input probe's capture, through a live SdlPlatform's event pump: keyboard and mouse presses
    # pushed onto SDL's event queue and a virtual gamepad's buttons and axes, checking what
    # captureRequest / capturedSource answer, routing by slot, and that a captured press still drives
    # its action; it exits nonzero on any miss. The platform is brought up with its window and input
    # alone (src/sdl_platform_testing.h), so the case needs no GPU device; where SDL cannot open a
    # window the demo prints the reason and exits 77, reported as skipped. Deterministic coverage of
    # the same rules is source_capture_test's.
    target_include_directories(retropp-input_probe-demo PRIVATE "${RETROPP_ENGINE_SOURCE_DIR}")
    retropp_add_program_test(NAME InputProbeExample.Verify TARGET retropp-input_probe-demo ARGS --verify)
    if(NOT IOS)
        set_tests_properties(InputProbeExample.Verify PROPERTIES SKIP_RETURN_CODE 77)
    endif()

    # ── Render-stats demo — a 1080p load bench behind a hi-fi deck. Nine controls each load a different
    # part of the renderer (sprite count, extra tile layers, Below lenses, blend-run splitting, region
    # Blooms, per-sprite rotation, a screen-space ripple, interpolation, the evaluation grid) while a
    # live readout reports presented-vs-callback frame rate, the last frame's cost split by phase, and
    # every issued/skipped counter — so a number can be tied to a cause. The deck's knobs turn by sprite
    # transform and its lamps light by palette; mouse, keyboard and gamepad all reach every control.
    # Six embedded indexed sheets + eleven palette images, all generated (assets/gen_render_stats_assets.py).
    # Dev-run only; the device-free suites are the CI signal.
    retropp_add_example(render_stats)

    # ── Game Boy player — a hosted machine's picture on screen and nothing else. Asks for a ROM through
    # the native file picker (the SDL_DIALOG opt-in at the top of this file), hosts it, advances it one
    # frame per engine tick, and submits its completed frames as a layer's content at 6×. It ships no
    # ROM: the image is the developer's own, read at runtime. Dev-run only — it needs a display and a
    # file, so CI compiles it and never runs it.
    retropp_add_example(gb_player)
    # ── SNES player — the same two-machine picture on the SNES core, with the cartridge's sound and a
    # built-in demo cartridge, so it runs without a file. CI runs its --verify (the cadence test below).
    retropp_add_example(snes_player DIRECTORY snes/player)
    # The SNES player assembles the demo cartridge in process — its 65816 program and its SPC700 sound
    # driver — so it links both assemblers, reaches the tools/ headers, and includes the shared cartridge
    # from the repo root.
    target_link_libraries(retropp-snes_player-demo PRIVATE snaggletooth_cpu65816 snaggletooth_spc700)  # both pull snaggletooth::snaggletooth PUBLIC
    target_include_directories(retropp-snes_player-demo PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/snaggletooth/tools)
    # ── SNES co-execution — the demo cartridge running on its own thread beside a panel that reads and
    # writes the places inside it: the palette, video RAM's tiles, the sprite's work-RAM bytes and a byte
    # of the image the cartridge reads every frame. It hosts the same shared cartridge the player does, so
    # it links and includes the same. CI runs its --verify (registered below).
    retropp_add_example(snes_coexecution DIRECTORY snes/coexecution)
    target_link_libraries(retropp-snes_coexecution-demo PRIVATE snaggletooth_cpu65816 snaggletooth_spc700)
    target_include_directories(retropp-snes_coexecution-demo PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/snaggletooth/tools)
    # ── SNES machine state — the demo cartridge in a window, with a key that takes the machine's whole
    # state and a key that puts it back. It hosts the same shared cartridge the player does, so it links
    # and includes the same. CI runs its --verify (registered below).
    retropp_add_example(snes_machine_state DIRECTORY snes/machine_state)
    target_link_libraries(retropp-snes_machine_state-demo PRIVATE snaggletooth_cpu65816 snaggletooth_spc700)
    target_include_directories(retropp-snes_machine_state-demo PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/snaggletooth/tools)
    # ── SNES sound driver — a media-player faceplate for a driver hosted the way an SNES game carries one:
    # 65816 init and tick code, and an SPC700 sound program the init uploads to the audio unit. Its three
    # sources are registered as paths, so the build bakes each with its own instruction set's assembler.
    # CI runs its --verify (registered below).
    retropp_add_example(snes_driver DIRECTORY snes/driver)

    # The SNES audio unit driven by the game the way the console's CPU drives it: the ports, audio RAM and
    # the S-DSP's registers as places on a Vm::SNES, with no 65816 program at all — eight voices on four
    # waves, the frames through a queue to the device, a panel of voice columns.
    retropp_add_example(snes_apu DIRECTORY snes/apu)

    # The SNES sampler: audio files registered on the library — five the engine converts to the chip's
    # sample format, one of them longer than the chip's audio RAM and streamed, and one already in it —
    # played through the console's sound chip with play(id, Cue{.voice, .effect}) on an AudioSystem::SNES;
    # a panel of voice columns with each voice's sample, pitch, volume, pan and effect. CI runs its
    # --verify (registered below).
    retropp_add_example(snes_sampler DIRECTORY snes/sampler)

    # ── Curve demo — plots a Catmull-Rom curve through waypoints, a constant-speed atDistance walker, and
    # a Hermite curve, using a tiny in-memory marker atlas (no committed asset). Dev-run only; the live
    # SdlPlatform/Renderer path is the CI compile signal for the curve primitive's example host.
    retropp_add_example(curve_demo)

    # ── Path-walker demo — three movers walk ONE visible curve at once: a constant-speed walker, an eased
    # walker on the same path, and a Tween-driven walker whose multi-segment distance profile advances,
    # backs up, then continues. Each mover is an oriented sprite rotated from its walker's facing, so
    # position AND heading come from the walker. Dev-run only; the live SdlPlatform/Renderer path is the CI
    # compile signal for the path-walker example host.
    retropp_add_example(path_walker_demo)

    # ── Sprite-path demo — several slow movers on looping paths, each exercising one part of the sprite-path
    # orchestrator: a walk-cycle sprite that mirrors along a patrol line, an arrow that noses along a
    # multi-point loop, a shuttle on a Hermite arc that eases out and reverses, a tumbler that rotates and
    # breathes at once, a corner-pivot swinger, a mover on a pre-authored curve, and a shadow twin that reads
    # the raw sample. Dev-run only; the live SdlPlatform/Renderer path is the CI compile signal.
    retropp_add_example(sprite_path_demo)

    # ── Sprite-patrol demo — the SEQUENCE + INTERRUPT layer: chained-leg patrol routes (with a wait node and
    # a sentinel post), the four sequence PlaybackModes, and the interrupt stack (detour / dodge depth-2 /
    # chase loop + explicit pop) with exact resume. Dev-run only; the live SdlPlatform/Renderer path is the
    # CI compile signal for the sprite-path sequencing gate.
    retropp_add_example(sprite_patrol_demo)

    # ── Articulation demo — sprite anchors + pivot placement + per-sprite z, all on one layer: a
    # multi-sprite crab-bot chained by anchor re-feeds (child x/y = parent anchor(joint, Space::Layer),
    # child pivot = its own anchor(socket, Space::Quad)), z keys stacking the parts against a deliberately
    # front-first submission, anchors
    # mirroring under a facing flip, and a quadratic Curve trail pinned to the tail anchor. Hand-built
    # art, no asset files. Dev-run only; the live SdlPlatform/Renderer path is the CI compile signal.
    retropp_add_example(articulation_demo)

    # ── Curve-region demo — confines a gentle built-in effect to a true QUADRATIC-curved boundary and
    # shows it beside a sampled-polygon approximation of the same arc, so the no-facets win reads. Dev-run
    # only; the live SdlPlatform/Renderer path is the CI compile signal for the curve region gate.
    retropp_add_example(curve_region_demo)

    # ── Curve-mask region demo — confines a gentle built-in effect to a CUBIC (Catmull-Rom) curved boundary
    # evaluated exactly via a baked signed-distance mask, shown side by side with the faceted sampled-polygon
    # fallback of the same boundary so the no-facets win reads at a glance. Dev-run only; the live
    # SdlPlatform/Renderer path is the CI compile signal for the curve-mask gate + its two shaders.
    retropp_add_example(curve_region_mask_demo)

    # ── Stencil demo — the built-in region-erase effect: an EraseInside hole revealing a layer below (the
    # x-ray window), an EraseOutside porthole, a curved-boundary stencil, and a feathered edge beside a
    # hard one. Dev-run only; the live SdlPlatform/Renderer path is the CI compile signal for the stencil
    # pass + its two shaders (the SPIR-V + DXIL + MSL gen).
    retropp_add_example(stencil_demo)

    # ── ColorFill demo — the built-in region-confinable color fill: a solid filled shape, a stroked
    # colored ring, a curved colored path (fromCurve + stroke = a drawn line), and a shaped mul/add tint
    # over some art. A static scene (the effect is static by nature). Dev-run only; the live
    # SdlPlatform/Renderer path is the CI compile signal for the colorfill pass + its shader (SPIR-V + DXIL
    # + MSL gen).
    retropp_add_example(color_fill_demo)

    # ── Gleam demo — the built-in luminance-keyed diagonal sheen sweep (the marquee "shine"): a diagonal
    # band sweeps across six brightness bands so the luminance keying is visible (bright glints, dark stays
    # dark), with dev keys to explore gain/slant/width. Programmatic art, no PNG. Dev-run only; the live
    # SdlPlatform/Renderer path is the CI compile signal for the gleam pass + its shader (SPIR-V + DXIL + MSL).
    retropp_add_example(gleam)

    # ── Declared-cadence demo — two blocks moving identically, one declaring `.advancesEvery` and one not,
    # so the difference is only the declaration. The undeclared one develops the smooth/stepped wave a
    # multi-tick move produces when it is eased across a single tick; the declared one never does, and
    # trails by the ticks it declares. Programmatic art, no PNG. Dev-run only — the wave is an eyes-only
    # property, and the arithmetic under it is pinned device-free in tests/declared_cadence_test.cpp.
    retropp_add_example(declared_cadence)

    # ── Color-saturation demo — the built-in cross-channel desaturation: three copies of the same sprite
    # side by side (one at full saturation, one fully grayscale, one that a key toggles between the two via a
    # slow saturation tween), so the identity, the grayscale floor, and an animated grade all read at once.
    # Programmatic art, no PNG. Dev-run only; the live SdlPlatform/Renderer path is the CI compile signal for
    # the saturation pass + its shader (SPIR-V + DXIL + MSL).
    retropp_add_example(saturation)
    # ── Emission-field demo — region Bloom at a count no per-layer store could hold: every orb on screen
    # carries one, so every orb needs a field of its own, and the fields pack into a shared atlas sized to
    # their footprints. Keys walk the emitter count past the old eight-field ceiling (the notch on the count
    # bar) and sweep the reach, which shares one blur pass across every field carrying it. Programmatic art,
    # no PNG. Dev-run only; the live SdlPlatform/Renderer path is the CI compile signal for the atlas raster
    # + its per-page blur.
    retropp_add_example(emission_field)
    # ── Bloom demo — the built-in threshold-blur-add glow: three copies of the same horseshoe magnet (bare /
    # steady aura / breathing aura) + a whole-frame toggle over a starfield. The Bloom sprite chain path is
    # the CI compile signal.
    retropp_add_example(bloom)
    # ── Glow demo — the built-in authored-color aura: three copies of the same dark gem, each radiating a
    # DIFFERENT chosen tint (gold / ember / violet) the art nowhere contains, with a threshold toggle between
    # whole-silhouette and brightness-keyed emission. The Glow sprite chain path + its tint fields are the CI
    # compile signal.
    retropp_add_example(glow)
    retropp_add_example(swirl)
    # ── Custom-emission demo — a game-registered custom shader joins the emission grammar with a
    # `// @retropp:emission` line: two stages (examples/custom_emission/*.frag.hlsl), one with an emission()
    # body that authors a blue-mask glow, one declaration-only that takes the stock brightpass, shown at a
    # frame postEffect and on a Below-scope sprite lens. The shader scan + the emission-consumer variants on
    # SPIR-V + DXIL + MSL are the CI compile signal.
    retropp_add_example(custom_emission)
    # ── Custom-history demo — a game-registered custom shader reads what it wrote on the previous frame with a
    # `// @retropp:history` line: two stages (examples/custom_history/*.frag.hlsl), one retaining its own output
    # (a decaying trail), one whose history() body retains its input (a one-frame echo), each run on the frame and
    # on a sprite's own effects. The shader scan + the history variants on SPIR-V + DXIL + MSL are the CI compile
    # signal.
    retropp_add_example(custom_history)

    # ── Driver-hosting demo — a media-player faceplate hosting two synthetic sound drivers (one of each
    # family: RAM-flag mailbox + argument register) on one AudioSystem, with every handle verb under a
    # control: pads cue play(id) / play(id, Sfx), faders drive slots(...) and the vmDriver mixer bus, STOP /
    # EJECT perform the stop / close verbs, and the readout shows slots() read back live. Dev-run only.
    retropp_add_example(driver_hosting)

    # ── Mixed-driver-image demo — ONE hosted driver whose two images arrive by different routes: the tick
    # routine read out of a cartridge at runtime and handed over as bytes (no path, no policy, never in the
    # binary), beside the project's own setup image declared as an Embed path the build bakes. The cartridge
    # is destroyed before the driver is hosted, which is what copy-at-registration buys. Console + audio
    # device, no window.
    retropp_add_example(driver_mixed_images)

    # ── Window-drag demo — a borderless window with a game-drawn title bar: the strip is a WindowLoop
    # draggable region (the OS drags the window natively on a mouse press) AND the grab action drives the
    # automatic window movement (stick / d-pad / pointer move the window), plus programmatic center/nudge
    # via moveTo. Dev-run only; the live SDL_SetWindowHitTest + SDL_Set/GetWindowPosition path is the CI
    # compile signal.
    retropp_add_example(window_drag)

    # ── Random-tilemap demo — a programmatically generated map (no PNG): an RNG clamped to a TileCatalog's
    # sparse 16-bit ids fills an IndexGrid, assembleTilemap → asTileContent renders it. Dev-run only; the
    # live SdlPlatform/Renderer + tilemap-import path is the CI compile signal.
    retropp_add_example(random_tilemap_demo)

    # ── Tempest — the vector tube shooter drawn with real stroked color-fill regions. Dev-run only; the
    # live SdlPlatform/Renderer path is the CI compile signal for the example host.
    retropp_add_example(tempest_vector_demo)

    # ── Per-row effect data-table demo — a custom post-process effect reads a per-line horizontal-scale
    # ramp from an effect's paramTable (a curve a single sine can't express), domed slowly across the
    # frame, plus a region-confined pass. Dev-run only; the live SdlPlatform/Renderer + custom-shader +
    # row-data-store path is the CI compile signal.
    retropp_add_example(row_data_table_demo)

    # ── Blend-mode demo — the container blend modes: a translucent Half layer (DrawLayer::blend), four
    # mode circles and a half-subtract pane (Region::blend), and a frame-level Screen overlay
    # (FrameDrawState::blend). Static scene. CI runs its --verify on every platform: headless on a GPU
    # device with no window, it draws the demo's own frame and checks every blended pixel against the CPU
    # mirror. On Windows on ARM, whose runner has no GPU device, it exits 77 and the case counts as skipped.
    retropp_add_example(blend_mode_demo)
    retropp_add_program_test(NAME BlendModeExample.Verify TARGET retropp-blend_mode_demo-demo ARGS --verify)
    if(NOT IOS)
        set_tests_properties(BlendModeExample.Verify PROPERTIES SKIP_RETURN_CODE 77)
    endif()

    # ── Color-effects demo — day/night, flash, fade, tints, and an exposure lift, all as ColorFill +
    # a blend mode + alpha/fillIntensity at whole-frame and per-region scope (no bespoke color member).
    # Slow drift + gentle capped key-triggered flash only. Dev-run only; the live SdlPlatform/Renderer +
    # ColorFill + region-gate blend path is the CI compile signal.
    retropp_add_example(color_effects_demo)

    # ── Color-parity demo — the effect SCOPE distinction: one holed lattice over a scene, the same
    # ColorFill grade confined to the left half at Layer scope (a mode that reads its destination leaves the
    # holes clear) and the right half at Below scope (the tint reaches through the holes), cycling blend
    # modes. The layer-path precedent for a per-sprite effect. Static; A cycles the mode. CI runs its --verify
    # on every platform: headless on a GPU device with no window, it draws the demo's own frame at every mode
    # and checks the holes against the frame without the grade and every graded pixel against the CPU
    # mirror. On Windows on ARM, whose runner has no GPU device, it exits 77 and the case counts as skipped.
    retropp_add_example(color_parity_demo)
    retropp_add_program_test(NAME ColorParityExample.Verify TARGET retropp-color_parity_demo-demo ARGS --verify)
    if(NOT IOS)
        set_tests_properties(ColorParityExample.Verify PROPERTIES SKIP_RETURN_CODE 77)
    endif()

    # ── Sprite-blend demo — per-sprite Sprite::blend: a hero disc drifts across a scene carrying a Multiply
    # shadow decal and an Add flare, and a probe disc cycles every blend mode over the same background. CI
    # runs its --verify on every platform: headless on a GPU device with no window, it draws the demo's own
    # frame and checks every blended pixel against the CPU mirror. On Windows on ARM, whose runner has no
    # GPU device, it exits 77 and the case counts as skipped.
    retropp_add_example(sprite_blend_demo)
    retropp_add_program_test(NAME SpriteBlendExample.Verify TARGET retropp-sprite_blend_demo-demo ARGS --verify)
    if(NOT IOS)
        set_tests_properties(SpriteBlendExample.Verify PROPERTIES SKIP_RETURN_CODE 77)
    endif()
    retropp_add_example(sprite_effects_demo)

    # ── Sprite-mask demo — a sprite's image as a mask, decoupled from its texture. A drifting sprite's
    # maskShape() geometry feeds a pinned textureless Region, an overlay outline, an inflated aura, and a
    # coarse-budget hitbox — across flips / rotation / transform, re-queried each frame; the console
    # legend names which mechanism draws what (the exact forms are tested, never drawn; the trail is the
    # Sprite-copy art route for contrast). The live SdlPlatform/Renderer + maskShape() → Region path is
    # the CI compile signal (the trace + containment + the exact contains()/freezeMask() forms are proven
    # headlessly in sprite_mask_test).
    retropp_add_example(sprite_mask)

    # ── Palette-image demo — loads color PNGs one-pixel-per-entry via loadPaletteImage: a 4x4 hue grid
    # Embed (baked) walked through all 8 read orders, and an 8-step ramp LoadFromPath (copied beside the
    # binary, read from disk) — the sibling of the atlas-load demo, adding the asset-policy axis. Static,
    # manual stepping. Dev-run only; the live SdlPlatform/Renderer + loadPaletteImage + both asset
    # policies are the CI compile signal (the slicer math is proven headlessly in palette_image_slice_test).
    retropp_add_example(palette_image_demo)

    # ── Palette-update demo — a sunset drawn through one four-color palette, and the same colors as
    # swatches; keys step a color's red, green and blue, each step an updatePalette under the palette's own
    # handle. CI runs its --verify on every platform: headless on a GPU device with no window, it steps the
    # colors with the function the keys call and requires that the still picture recomposes the next frame,
    # reads every color back exactly in the picture and at its swatch, and that the store does not grow. On
    # Windows on ARM, whose runner has no GPU device, it exits 77 and the case counts as skipped.
    retropp_add_example(palette_update)
    retropp_add_program_test(NAME PaletteUpdateExample.Verify TARGET retropp-palette_update-demo ARGS --verify)
    if(NOT IOS)
        set_tests_properties(PaletteUpdateExample.Verify PROPERTIES SKIP_RETURN_CODE 77)
    endif()

    # ── Image-layer demo — a truecolor planet, loaded once with loadImage and shown on a raster layer over
    # a scrolling star field; keys move it, fit it to twice its size, spin it and step its alpha, so the
    # image composites by its own alpha over whatever is beneath. CI runs its --verify on every platform:
    # headless on a GPU device with no window, it loads the image under both policies, draws it, and
    # requires exact texels where the image is opaque, the backdrop where it is transparent, a blend
    # within one step at its soft edge, a fit of twice the size, no raster upload on any frame, a recompose
    # when the layer names a different image and a skip when it names the same one, and nothing drawn for
    # an id nobody minted. On Windows on ARM, whose runner has no GPU device, it exits 77 and the case
    # counts as skipped.
    retropp_add_example(image_layer)
    retropp_add_program_test(NAME ImageLayerExample.Verify TARGET retropp-image_layer-demo ARGS --verify)
    if(NOT IOS)
        set_tests_properties(ImageLayerExample.Verify PROPERTIES SKIP_RETURN_CODE 77)
    endif()

    # ── Atlas-release demo — four scenes of four sheets each, shown as a 2×2 of tile layers; SPACE goes to
    # the next scene, releasing the last scene's sheets and uploading its own, and H holds them instead, so
    # the status line shows the store's size standing still under release and growing under hold. CI runs
    # its --verify on every platform: headless on a GPU device with no window, it requires the store's size
    # to hold through the scenes under release and to grow under hold, a released sheet to draw nothing, a
    # handle minted again to draw its new sheet, ten thousand uploads and releases of one sheet to leave the
    # store its size, and a sheet taller than the store can be to throw. On Windows on ARM, whose runner has
    # no GPU device, it exits 77 and the case counts as skipped.
    retropp_add_example(atlas_release)
    retropp_add_program_test(NAME AtlasReleaseExample.Verify TARGET retropp-atlas_release-demo ARGS --verify)
    if(NOT IOS)
        set_tests_properties(AtlasReleaseExample.Verify PROPERTIES SKIP_RETURN_CODE 77)
    endif()

    # ── Fractional-scaling demo — a Super NES-sized picture in a window of no whole multiple, filled at the
    # largest scale that fits with the console's pixel aspect: a gridded checker that scrolls under the arrow
    # keys and a row of sprites walking at half a pixel a tick, whose edges move without shimmer. 1 and 2 switch
    # between whole multiples and the fractional fill, A steps the pixel aspect, S the sampling, F fullscreen;
    # each change prints the rect the renderer drew into. Dev-run only; the device cases in
    # fractional_scaling_device_test.cpp prove the blit.
    retropp_add_example(fractional_scaling)

    # ── Viewport-resize demo — the picture's size changed during play: a 160×144 picture of one well with a
    # falling block, which Space widens to 256×144 with a second well beside the first and narrows back, through
    # Renderer::viewport; outside fullscreen the demo sizes its window to each picture, and in fullscreen the
    # bars move with the shape. A crosshair follows the mouse in both pictures. F fullscreen, Escape quits.
    # Dev-run only; the device cases in viewport_resize_device_test.cpp and the cursor case in
    # viewport_resize_test.cpp prove the change.
    retropp_add_example(viewport_resize)

    # ── Canvas demo — the frame reaching the window's edges: the Game Boy Color picture placed by the rule, and in
    # the room beside it, black, the Game Boy preset's controls, placed from renderer.canvasBounds() and pressed by
    # every finger and by the mouse in the picture's pixels; four lines read the canvas's bounds, the picture's rect,
    # the placement and the orientation. SELECT or C switches the canvas, START or P the placement, O the
    # orientation, W the desktop window's shape. Dev-run only; the cases in canvas_test.cpp prove it.
    retropp_add_example(canvas)

    # ── Region-measure demo — what a region's effects measure: a panel look (its own stage,
    # shaders/panel.frag.hlsl) in a region over a quarter of the Game Boy Color picture, and a sweeping Gleam in a
    # region over a band of it. M switches both between RegionMeasure::Frame (they measure the picture) and
    # RegionMeasure::Shape (each measures its own box); the arrows steer a square. Dev-run only; the cases in
    # region_measure_test.cpp prove it.
    retropp_add_example(region_measure)

    # ── Virtual-controls demo — the engine's on-screen controls driving a hero in the Game Boy Color picture: the
    # Game Boy preset, the SNES preset on the SNES picture and the stick preset, stepped by a MODE button of the
    # example's own, placed in the room beside a wide picture and below a tall one and driven by every finger and, on
    # the desktop, by the mouse with the left button. Two lines read the preset, the scale, the canvas and whether the
    # controls are shown. + and - scale the controls, W the desktop window's shape, C the canvas, V the visibility.
    # Dev-run only; the cases in virtual_controls_test.cpp prove it.
    retropp_add_example(virtual_controls)

    # ── Late-frame demo — a square crossing the Game Boy screen one pixel a tick through WindowedHost, for
    # twenty seconds. The host renders one frame per refresh of the display and places the square at the time
    # that frame is shown, with at most one finished frame waiting for the screen.
    # Given a path, it logs one line a frame; at exit it prints the longest frame, the longest present and the
    # largest step in ticks. Dev-run only; the cases in windowed_host_test.cpp, platform_refresh_test.cpp and
    # display_link_test.cpp prove the pacing.
    retropp_add_example(late_frame)

    # ── Program-icon demo — the program's icon in the next of six color pairs every second, handed to
    # window().icon(): the Dock tile on macOS, the window and its taskbar button on Windows, the window on Linux;
    # the window draws the icon the system shows, with its name beneath. R puts the program's own icon back and R
    # again returns to the colors; a system that refuses the picture keeps its own, and the window says so. N, or a
    # tap on a touchscreen, steps through the two icons it declares by name, purple and red, and the program's own:
    # where the pictures show on the desktop, the launcher's icon and the recents card on Android, the home screen's
    # icon on iOS. It declares ICON, so the window on Linux and Windows shows examples/program_icon/icon.png from
    # the first frame, and the Android launcher and the iOS home screen show it as the program's icon. Dev-run only;
    # the cases in window_icon_test.cpp and named_icon_test.cpp prove the window's icon.
    retropp_add_example(program_icon ICON examples/program_icon/icon.png
                        ALTERNATE_ICONS examples/program_icon/purple.png examples/program_icon/red.png)

    # ── Background demo — a cartridge on its own thread, its picture changing color every frame, across the
    # program leaving the screen and coming back. Once a second it prints its uptime, the tick count and the
    # cartridge's frame count. On Android the machine parks and its battery save is written as the program
    # leaves; on the return the game pauses it behind a pause screen until a press, and it steps on at the
    # hardware's rate. Dev-run only; the cases in app_lifecycle_test.cpp prove it.
    retropp_add_example(background DIRECTORY mobile/common/background)

    # ── Safe-area demo — the Game Boy Color picture with its edge bordered, and four lines rewritten every
    # frame: the window's size, the usable display size, the rect the picture is drawn into and the fill. S or a
    # press on the lines switches the fill; F or a press elsewhere hides or shows the window's chrome. On Android the window is the screen: the picture is
    # drawn inside its safe area, the chrome is the system bars, and the picture grows into the room they leave
    # when they hide. Dev-run only; the cases in screen_test.cpp prove it.
    retropp_add_example(safe_area DIRECTORY mobile/common/safe_area)

    # ── Touch demo — the Game Boy Color picture with a disc under every finger, numbered, a fading ring where
    # one lifts, a tile per touch gesture lit when it fires or while it holds, a square the drag moves, a ring the
    # pinch shrinks and grows, and the crosshair the first finger drives as the pointer. Every finger edge and gesture prints a line. Dev-run only; the cases in
    # touch_test.cpp and input_probe --verify prove it.
    retropp_add_example(touch DIRECTORY mobile/common/touch)

    # ── Cracked-wall demo — a brick wall over a drifting background, colored through three 16-bit RGBA
    # palette images (loadPaletteImage). The holes are the palette entries' own alpha: an alpha-0 entry
    # discards (the moving background shows through), a partial-alpha entry blends. A Tween eases a
    # fracture sprite layer in. Dev-run only; the live loadPaletteImage / loadAtlas / Tween path is the CI
    # compile signal.
    retropp_add_example(wall_cracks_demo)

    # ── Numberator — a working calculator styled after classic Mac OS, a non-game UI on the engine. The
    # chrome (window, title bar, sunken display) is a tilemap assembled from a map PNG + a catalog; the
    # keys are sprites that flip X+Y to look pressed; digits/labels are transparent glyph sprites. A
    # multi-file example (every .cpp in the dir compiles in); every asset is an embedded PNG.
    retropp_add_example(Numberator)

    # ── Tile-rotation demo — a box frame assembled from ONE corner tile + ONE edge tile in their four 90°
    # rotations (TileCatalogEntry::rotation), plus a square glyph sprite and a non-square arrow sprite that
    # rotate on a key (the arrow transposes its read at 90°/270°). Dev-run only; the live SdlPlatform/
    # Renderer + tile/sprite rotation path is the CI compile signal (the permutation math is proven
    # headlessly in tile_attributes_test's SourceCellTexel cases).
    retropp_add_example(tile_rotation_demo)

    # ── Audio-pack demo — the audio-pack backend: register a .wav and a .ogg on the AudioLibrary and play
    # them through a bare AudioSystem, exactly as a chiptune plays. The Pcm AudioIds dispatch to the file
    # decoder (dr_wav / stb_vorbis); the VM/APU stays dormant. Dev-run only (audio, never auto-launched);
    # the live decode + AudioSystem path is the CI compile signal (the decode math is proven headlessly in
    # audio_pcm_pack_test). Its .wav/.ogg ride along beside the binary (LoadFromPath default).
    retropp_add_example(audio_pack_demo)

    # ── Audio mixer — four on-screen volume sliders (Master + Music/SFX/Vocals) the developer adjusts
    # live, over a sustained Music tone, a Vocals tone, and an SFX blip, each its own AudioSystem all
    # reading the one shared AudioMixer. Makes the perceptual taper audible (half-slider sounds about
    # half) and proves per-bus routing (pull one bus down, only it quiets). All four tones register
    # Embed, so the auto-scan bakes them in — nothing ships beside the binary. Dev-run only; the live
    # AudioSystem + AudioMixer + tile/input path is the CI compile signal.
    retropp_add_example(audio_mixer_demo)

    # ── Polterball — a hybrid arcade game (Breakout paddle/ball × Pac-Man pellet maze + pursuit +
    # power-pellet reversal × carvable soft walls): the ball is the pellet-eater and the ghosts hunt
    # the BALL, steered only through paddle english. Multi-file (sim / ghost AI / assets / feel /
    # audio / render), three embedded indexed PNGs + 7 embedded chiptune SFX — the binary is fully
    # self-contained. Dev-run only; the live SdlPlatform/Renderer/loadAtlas/audio/analog path plus
    # the Curve (eyes homing), AnimationPlayer (palette pulse + skirt wave), Tween (feel), and
    # Add-blend ColorFill region (ignite glow) consumers are the CI compile signal.
    retropp_add_example(polterball)

    # ── Vantium — a Uridium-style bidirectional dreadnought strafer, and a broad renderer
    # showcase: parallax star layer under a Blank-wrapped sectional deck with index-0 hull holes,
    # tile orientation via flips + Rot90 (one hazard/corner/pipe art, every edge), frame animation
    # (Manta banks, pooled explosion clips) AND palette animation (pod glow, star twinkle, wave
    # liveries), spinning-mine per-sprite Transforms, Curve/ArcLengthTable squadron paths, Add/
    # Multiply regions + a deck-confined Ripple, a rich 16×16 gradient font, and a live START
    # toggle of the EvaluationGrid. Multi-file; three embedded PNGs + 7 embedded SFX — the binary
    # is self-contained. Dev-run only; the live full-surface path is the CI compile signal.
    retropp_add_example(vantium)
    retropp_add_example(vm_threads)

    # ── Worker pool — two rooms of actors from one seed, side by side: the left stepped through
    # WorkerPool{platform} while the frame renders, the right through a pool with no workers, so its
    # steps run when the batch is collected; the readout shows each collect's time and whether the two
    # rooms match. The font and palettes are embedded (examples/worker_pool/assets/).
    retropp_add_example(worker_pool)

    # The worker pool's results, against a plain loop: 256 actors for 600 ticks stepped through
    # WorkerPool{platform}, {platform, 0} and {platform, 3}, each pool's room compared with the loop's
    # after every tick, and WorkerPool{platform}.workers() against the count the platform's cores give;
    # it prints submit's and a finished collect's cost and exits nonzero on any mismatch. The platform
    # is brought up with its window and input alone (src/sdl_platform_testing.h), so the case needs no
    # GPU device; where SDL cannot open a window the demo prints the reason and exits 77, reported as
    # skipped.
    target_include_directories(retropp-worker_pool-demo PRIVATE "${RETROPP_ENGINE_SOURCE_DIR}")
    retropp_add_program_test(NAME WorkerPoolExample.Verify TARGET retropp-worker_pool-demo ARGS --verify)
    if(NOT IOS)
        set_tests_properties(WorkerPoolExample.Verify PROPERTIES SKIP_RETURN_CODE 77)
    endif()

    # ── Ferryman — a hybrid arcade game (open-sea rescue-and-carry × a toned-down bullet hell):
    # collect stranded souls from the islets and sail them home — every soul aboard slows the
    # ferry, pays escalating on delivery, AND occasionally fires back (there is no fire button;
    # the crew fights, the ferryman sails). Three enemy craft classes fire straight, readable
    # bullets; an abductor steals waiting souls and losses come back as mutant hunters. Multi-file
    # (sim / rival AI / assets / feel / audio / render), four embedded indexed PNGs + 30 embedded
    # PALETTE IMAGES (every color via loadPaletteImage) + 7 embedded chiptune SFX — the binary is
    # fully self-contained. Dev-run only; the live SdlPlatform/Renderer/loadAtlas/loadPaletteImage/
    # audio path plus the two-plane parallax scroll, the 32×32-macro-tile stamping, the Add-blend
    # beam/glow regions, the Curve/ArcLengthTable abductor swoop, and the palette-cycle clips
    # (sea shimmer, beacon glow, running lights) are the CI compile signal.
    retropp_add_example(ferryman)

    # ── Save-store demo — persistence without a window: a console program that resolves the
    # platform save directory from the application identity (EngineConfig::identity), writes
    # a versioned document,
    # reads it back, then bumps the schema version and reads again through a registered
    # migration step — printing every stage. Run it twice: the second run finds the first
    # run's document on disk, the point of the whole subsystem. Headless (no window, no GPU,
    # no audio device); dev-run only; the live SDL_GetPrefPath + atomic-write path is the CI
    # compile signal (the store's behavior is proven headlessly in save_store_test).
    retropp_add_example(save_store_demo)

    # ── User-files demo — the other half of the per-user directory: a console program that resolves
    # the same location the save store does, writes a small tree of extracted assets into it,
    # reads one back, and points EngineConfig::assetRoot at the result. It prints both stores'
    # resolved directories side by side, which is the one-resolution property made visible, and
    # shows a path that tries to leave the store being refused. Run it twice: the second run finds
    # the first run's files. Headless (no window, no GPU, no audio device); dev-run only; the live
    # SDL_GetPrefPath + atomic-write path is the CI compile signal (the behavior is proven
    # headlessly in user_files_test).
    retropp_add_example(user_files_demo)

    # ── Portable install demo — the player decides where the game's files go: a console program whose
    # config allows a portable install (EngineConfig::portable, allowFile), then writes a save through a default
    # SaveStore and a file through a default UserFiles and prints where both landed — the per-user directory, or,
    # with a portable.txt beside the executable, a directory beside it. Headless (no window, no GPU, no audio
    # device); dev-run only.
    retropp_add_example(portable_install)

    # ── Typed text demo — a seven-place name field: a tick that leaves the field open declares
    # platform.textInput() and takes textEntered(); a key that types drives no action while it does (F types
    # an F instead of flashing the label). Windowed; dev-run only.
    retropp_add_example(text_input)

    # ── Data-assets demo — the third ingestible family: bytes the engine stores and never interprets.
    # A console program registering the same corpus three ways — an Embed character table baked into the
    # binary, a corpus extracted into the player's own directory and registered by path (the per-type
    # LoadFromPath default, so nothing is baked), and a derived index handed over as ready bytes — then
    # decoding the corpus through the table and printing the strings. It prints where each one's bytes
    # came from, which is the whole distinction the policy expresses. Headless (no window, no GPU, no
    # audio device); dev-run only; the behavior is proven headlessly in data_library_test.
    retropp_add_example(data_assets)

    # ── Cartridge-assets demo — pulling content out of a cartridge the game hosts. Registers the
    # image as a data asset (no policy argument, so the LoadFromPath default keeps it out of the
    # binary), hosts it, declares the places its tile art and name table live at, and reads them:
    # tiles arrive as plain bytes in the hardware's 2bpp layout and are decoded and printed here, a
    # tile is patched in the hosted image to show writing works, and gb::WorkRam is read through the
    # same verb to show a shipped constant is just another place. The cartridge is authored by
    # assets/gen_cartridge_assets.py, so nothing here comes from anyone's ROM. Headless (no window,
    # no GPU, no audio device); dev-run only; the behavior is proven headlessly in
    # region_access_test / gb_regions_test / host_rom_test.
    retropp_add_example(cartridge_assets)

    # ── Rom-run demo — a hosted cartridge living its own life, watched and steered while it runs.
    # Authors a commercial-shaped little game in-code (assembled by the engine's own SM83 assembler),
    # hosts it, declares its frame counter and echo cells, and run()s it: the machine holds hardware
    # cadence on its own thread while this program measures it at {1,1} / {2,1} / {1,2} / {0,1},
    # round-trips a write through the guest's own loop, and parks/resumes it mid-count. Headless
    # (no window, no GPU, no audio device). CI runs it with --verify on every platform: the demo
    # asserts each measured rate within ±5% of its factor's target (paused exactly still, the echo
    # byte exact) and exits nonzero on violation — so the governor holding real wall-clock cadence
    # is CI-checked with the printed measurements captured in the test log. Deterministic coverage
    # of the same machinery is rom_run_test's.
    retropp_add_example(rom_run)
    retropp_add_program_test(NAME RomRunExample.HoldsHardwareCadenceLive TARGET retropp-rom_run-demo ARGS --verify)

    # ── Machine state — a Game Boy cartridge in a window, with a key that takes the machine's whole
    # state and a key that puts it back. With --verify it runs headless: a state put back gives the
    # same bytes, the frames and the sound after a restore are the first run's, a machine that has
    # never run carries on from a state, and bytes that are not its own are refused.
    retropp_add_example(gb_machine_state)
    retropp_add_program_test(NAME GbMachineStateExample.Verify TARGET retropp-gb_machine_state-demo ARGS --verify)

    retropp_add_program_test(NAME SnesPlayerExample.HoldsHardwareCadenceLive TARGET retropp-snes_player-demo ARGS --verify)

    # The SNES co-execution demo, headless: it declares its four places on the demo cartridge, advances
    # it a tick at a time, round-trips a palette word and the sprite's X, and checks that a step patched
    # into the image moves the sprite that far a frame; it exits nonzero on any miss. Deterministic
    # coverage of the same verbs is snes_backend_places_test's and snes_regions_test's.
    retropp_add_program_test(NAME SnesCoexecutionExample.Verify TARGET retropp-snes_coexecution-demo ARGS --verify)
    retropp_add_program_test(NAME SnesMachineStateExample.Verify TARGET retropp-snes_machine_state-demo ARGS --verify)

    # The SNES sound driver demo, headless on a capture sink: it hosts the driver, plays a song, the effect
    # and a fade through the handle, and checks what the driver publishes and what the output carries; it
    # exits nonzero on any miss. Deterministic coverage of the resident verbs is snes_backend_driver_test's.
    retropp_add_program_test(NAME SnesDriverExample.Verify TARGET retropp-snes_driver-demo ARGS --verify)

    # The SNES audio-unit demo, headless: the game greets the boot program on the ports, loads a sample into
    # audio RAM, sets the S-DSP up through its registers, keys a voice on and hears it, and keys it off; it
    # exits nonzero on any miss. Deterministic coverage of the same places is snes_apu_places_test's.
    retropp_add_program_test(NAME SnesApuExample.Verify TARGET retropp-snes_apu-demo ARGS --verify)

    # The SNES sampler demo, headless on a listening sink: a one-shot audio file cued through the chip
    # sounds and plays out, the looping .brr with an echo keeps sounding until its voice is stopped, two
    # voices cued together stop with stop(), and a six-second file longer than audio RAM plays through
    # with its silences where the file has them; it exits nonzero on any miss. Deterministic coverage of
    # the same path is snes_sampler_test's and snes_stream_test's.
    retropp_add_program_test(NAME SnesSamplerExample.Verify TARGET retropp-snes_sampler-demo ARGS --verify)

    # ── Guest-escape demo — a running cartridge hands control to native code and carries on.
    # Authors a cartridge whose loop calls its own routine every frame, hosts it and run()s it, then
    # tells the story in two acts: an escape at that routine counts the calls from C++ while the
    # machine runs on its own thread, and then the routine is REPLACED with no engine verb for it —
    # its first byte patched to a return through the ordinary write surface, an escape declared there,
    # and the answer computed natively and left where the routine promised its caller it would be.
    # Headless (no window, no GPU, no audio device). CI runs it with --verify on every platform: the
    # demo asserts one fire per frame the guest lived in each act (measured against the guest's OWN
    # frame counter — how many frames fit a wall-clock window varies, the relation does not), the
    # cartridge's own rule answering before the replacement and this program's answer after it, and
    # exits nonzero otherwise. Deterministic coverage of the same machinery is guest_escape_test's
    # and sameboy_escape_test's.
    retropp_add_example(guest_escape)
    retropp_add_program_test(NAME GuestEscapeExample.EscapesAndAnswersARunningCartridge TARGET retropp-guest_escape-demo ARGS --verify)

    # ── Guest-nesting demo — native code calling INTO the cartridge, and giving the guest back.
    # Authors a cartridge with three routines of its own — a damage rule its loop asks every frame, a
    # generator that advances a seed it keeps, and a decompressor the loop never calls — hosts it and
    # run()s it, then tells the story in two acts: a replacement answers the damage rule natively and
    # builds its answer by calling the cartridge's OWN generator nested inside the escape, on the
    # machine's own thread; then, with the machine parked, this program calls the cartridge's own
    # decompressor on a packed table the game never reached. Headless (no window, no GPU, no audio
    # device). CI runs it with --verify on every platform: the demo asserts one nested generator call
    # per native answer, a seed that advanced exactly as the cartridge's own arithmetic would, the
    # published damage being this program's rule over the guest's number, and the unpacked bytes —
    # and exits nonzero otherwise. Deterministic coverage of the same machinery is
    # guest_nesting_test's and sameboy_nesting_test's.
    retropp_add_example(guest_nesting)
    retropp_add_program_test(NAME GuestNestingExample.CallsTheCartridgesOwnRoutines TARGET retropp-guest_nesting-demo ARGS --verify)

    # ── Co-execution demo — the whole seam in one program, on one panel, while it runs.
    # Authors one cartridge — a loop that walks a marker by a step it reads from its own ROM, asks
    # its own damage rule for a number, and calls its own end-of-frame routine — hosts it, names its
    # places (the console's own gb::Hram, a table in bank 2 through gb::banked, a byte inside the
    # image itself), binds two of its routines, declares an observing escape and a replacement, and
    # runs it. The panel reads the guest live from the per-step publish and shows what each verb did:
    # the speed factor, the guest's own counters, which rule answered the damage, what the
    # replacement's nested calls did to the cartridge's generator and its seed, and — with the
    # machine parked — what its own decompressor produced and what its pointer table points at.
    # The guest's own picture is not drawn: a hosted machine's framebuffer is a separate surface.
    # Dev-run only; the live SdlPlatform/Renderer + Vm path is the CI compile signal (the seam is
    # proven headlessly in rom_run, guest_escape, guest_nesting and their test suites).
    retropp_add_example(coexecution)

    # ── Exit-snapshot demo — the application-exit guard as a visible round-trip over the persistence
    # core. Two quit routes each run a close-out guard that saves a snapshot before teardown: C runs a
    # CALLBACK guard (write + Proceed at once), G runs a MULTI-TICK guard (a short fade returning NotYet,
    # then write + Proceed); Esc / the window-close button is a plain quit that saves nothing — and even
    # the OS close routes through the same guard. This session's random numbers show as white bars; on
    # relaunch the loaded snapshots (green = callback, cyan = gates) match the PRIOR session's numbers,
    # proving they were restored. Dev-run only; the live SdlPlatform/Renderer + SaveStore path is the CI
    # compile signal (the exit surface is proven headlessly in exit_guard / exit_multitick).
    retropp_add_example(exit_snapshot)

    # ── LAN link demo — two copies of one program find each other on the local network and link, and each
    # player's square moves on both screens. Each copy announces its listening port to every broadcast
    # address on a datagram socket, dials a copy it hears, and sends its position on the stream every tick;
    # --join host:port dials an address instead. --verify runs the link over the in-process pair and over a
    # loopback socket, finds a peer from the sender a datagram names and decides which of two copies dials,
    # sends to the broadcast address, reads a closed peer as closed and reads --join's argument, with no
    # window and no GPU device, on every platform.
    retropp_add_example(lan_link)
    retropp_add_program_test(NAME LanLinkExample.Verify TARGET retropp-lan_link-demo ARGS --verify)

    # ── Link room — one server with no window and any number of windowed copies that dial it; each player's
    # square moves on every screen. --serve [port] runs the server: a link listening on a TCP port, ticked by a run
    # loop with no window, no GPU device and no Platform, that welcomes each player with its seat, relays every
    # player's seat and position to every other player and tells them when a player leaves. --join host:port opens
    # a window that dials it. --verify runs a server and three copies on the loopback in one process, with no
    # window and no GPU device, on every platform.
    retropp_add_example(link_room)
    retropp_add_program_test(NAME LinkRoomExample.Verify TARGET retropp-link_room-demo ARGS --verify)
endif()

# ── Reflect the accumulated custom shaders into ScreenSpaceEffect's param union ──
# Produces the shared custom_effect_fields.inc (#include'd inside the struct) + custom_effect_packers.h
# every TU compiles against. Generated at configure time for immediate correctness (the very first build +
# clangd), and re-generated at build time when a shader's cbuffer changes. retroppengine — hence every
# consumer linking it — depends on it.
#
# Deferred to the END of the top-level directory (mirroring retropp_finalize_assets) so the reflected set
# covers a CONSUMER's shaders too: a consumer's retropp_autocompile_shaders(<consumer>) call runs at the
# top level, AFTER add_subdirectory(engine) has returned. DEFER still fires during the configure phase
# (at directory-end, before generate), so first-build + clangd correctness is preserved. When the engine
# is the top-level project, its own examples' autocompile calls already ran before the deferred call, so
# the reflected set — and the generated files — are byte-identical to the non-deferred order.
#
# gen_effect_fields.cmake is addressed via RETROPP_ENGINE_SOURCE_DIR, not CMAKE_CURRENT_SOURCE_DIR: once
# deferred, this runs in the top-level (consumer) scope where CMAKE_CURRENT_SOURCE_DIR would be the
# consumer's root — the same relocatability reason gen_shader.cmake uses it.
function(retropp_finalize_effect_fields)
    get_property(_retropp_custom_shaders GLOBAL PROPERTY RETROPP_CUSTOM_SHADERS)
    if(_retropp_custom_shaders)
        list(REMOVE_DUPLICATES _retropp_custom_shaders)
    endif()
    execute_process(COMMAND ${CMAKE_COMMAND}
            "-DSHADERS=${_retropp_custom_shaders}"
            "-DOUT_FIELDS=${RETROPP_EFFECT_FIELDS}"
            "-DOUT_PACKERS=${RETROPP_EFFECT_PACKERS}"
            -P "${RETROPP_ENGINE_SOURCE_DIR}/shaders/gen_effect_fields.cmake"
        RESULT_VARIABLE _retropp_eff_rc)
    if(NOT _retropp_eff_rc EQUAL 0)
        message(FATAL_ERROR "gen_effect_fields.cmake failed (${_retropp_eff_rc})")
    endif()
    add_custom_command(
        OUTPUT "${RETROPP_EFFECT_FIELDS}" "${RETROPP_EFFECT_PACKERS}"
        COMMAND ${CMAKE_COMMAND}
                "-DSHADERS=${_retropp_custom_shaders}"
                "-DOUT_FIELDS=${RETROPP_EFFECT_FIELDS}"
                "-DOUT_PACKERS=${RETROPP_EFFECT_PACKERS}"
                -P "${RETROPP_ENGINE_SOURCE_DIR}/shaders/gen_effect_fields.cmake"
        DEPENDS ${_retropp_custom_shaders}
                "${RETROPP_ENGINE_SOURCE_DIR}/shaders/gen_effect_fields.cmake"
        COMMENT "Reflecting custom-shader params into ScreenSpaceEffect (gen_effect_fields)"
        VERBATIM)
    add_custom_target(retropp-effect-fields DEPENDS "${RETROPP_EFFECT_FIELDS}" "${RETROPP_EFFECT_PACKERS}")
    add_dependencies(retroppengine retropp-effect-fields)
endfunction()
cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL retropp_finalize_effect_fields)

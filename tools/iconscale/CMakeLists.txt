# retropp-iconscale: makes an icon's renditions from the one picture a program declares (retropp_add_program's
# ICON or APPLE_ICON). `retropp-iconscale <in> <size> <out.png>` scales the picture in a PNG, or the largest
# rendition stored as a PNG in an ICNS file, to size × size by area averaging and writes an 8-bit RGBA PNG. A project of its own, so a cross build (Android, iOS) can configure it for the build
# machine with the build machine's own compiler; a native build adds it as a subdirectory the first time a
# rendition needs it, and a tree that declares no icon never configures it. LODEPNG_SOURCE names lodepng's source
# file and defaults to the engine's vendored copy.
cmake_minimum_required(VERSION 3.28)
project(retropp-iconscale LANGUAGES CXX)

if(NOT DEFINED LODEPNG_SOURCE)
    set(LODEPNG_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/lodepng/lodepng.cpp")
endif()
get_filename_component(_iconscale_lodepng_dir "${LODEPNG_SOURCE}" DIRECTORY)

add_executable(retropp-iconscale iconscale.cpp "${LODEPNG_SOURCE}")
target_include_directories(retropp-iconscale SYSTEM PRIVATE "${_iconscale_lodepng_dir}")
target_compile_features(retropp-iconscale PRIVATE cxx_std_20)
# The engine's warning set applies to the tool's own source; lodepng is third-party source and compiles without it.
if(COMMAND retropp_set_warnings)
    retropp_set_warnings(retropp-iconscale)
endif()
if(MSVC)
    set_source_files_properties("${LODEPNG_SOURCE}" PROPERTIES COMPILE_OPTIONS "/w")
else()
    set_source_files_properties("${LODEPNG_SOURCE}" PROPERTIES COMPILE_OPTIONS "-w")
endif()

# The names of a program's built-in icons read from their files (cmake/RetroppAlternateIcons.cmake):
# cmake -DMODULE=<path to RetroppAlternateIcons.cmake> -P tests/alternate_icon_names.cmake.
#
# Each accepted list of files must give its names in the order given. Each refused list must stop with a message naming
# what is wrong; a refusal is a fatal error, which would end this script, so each one runs in a child cmake -P of this
# file with REFUSE set to the files, separated by spaces. Any miss is a fatal error naming it.

cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED MODULE)
    message(FATAL_ERROR "alternate_icon_names.cmake: -DMODULE=<path to RetroppAlternateIcons.cmake> is required")
endif()
include("${MODULE}")

# The child: read the one list and stop. Returning is the list accepted, which the parent counts as a miss.
if(DEFINED REFUSE)
    separate_arguments(_files UNIX_COMMAND "${REFUSE}")
    retropp_alternate_icon_names(game ALTERNATE_ICONS _names ${_files})
    return()
endif()

set(_misses "")

macro(_accepts _expected)
    retropp_alternate_icon_names(game ALTERNATE_ICONS _names ${ARGN})
    if(NOT _names STREQUAL "${_expected}")
        string(APPEND _misses "\n  ${ARGN} gave ${_names}; expected ${_expected}")
    endif()
endmacro()

macro(_refuses _files _named)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" "-DMODULE=${MODULE}" "-DREFUSE=${_files}" -P "${CMAKE_CURRENT_LIST_FILE}"
        RESULT_VARIABLE _result
        OUTPUT_VARIABLE _output
        ERROR_VARIABLE _output)
    # CMake wraps a message's lines, so the words are matched with every run of spaces and newlines as one space.
    string(REGEX REPLACE "[ \n]+" " " _output "${_output}")
    if(_result EQUAL 0)
        string(APPEND _misses "\n  \"${_files}\" was accepted")
    elseif(NOT _output MATCHES "${_named}")
        string(APPEND _misses "\n  \"${_files}\" was refused without the words \"${_named}\": ${_output}")
    endif()
endmacro()

_accepts("night;festival_2" art/night.png art/festival_2.png)
_accepts("dawn"             /abs/path/dawn.icns)
_accepts("a9"               a9.png)

_refuses("Night.png"               "ALTERNATE_ICONS Night.png names an icon Night; a name is lowercase letters")
_refuses("night-sky.png"           "ALTERNATE_ICONS night-sky.png names an icon night-sky; a name is lowercase")
_refuses("2night.png"              "ALTERNATE_ICONS 2night.png names an icon 2night; a name is lowercase")
_refuses("a/night.png b/night.png" "ALTERNATE_ICONS a/night.png and b/night.png both name night; each icon has its own")

if(_misses)
    message(FATAL_ERROR "alternate_icon_names.cmake:${_misses}")
endif()

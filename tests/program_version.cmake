# A program's version read as its code and its short form (cmake/RetroppProgramVersion.cmake):
# cmake -DMODULE=<path to RetroppProgramVersion.cmake> -P tests/program_version.cmake.
#
# Each accepted version must give its code and its short form, the largest of each component included. Each refused
# version must stop with a message naming what is wrong; a refusal is a fatal error, which would end this script, so
# each one runs in a child cmake -P of this file with REFUSE set to the version. Any miss is a fatal error naming it.

cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED MODULE)
    message(FATAL_ERROR "program_version.cmake: -DMODULE=<path to RetroppProgramVersion.cmake> is required")
endif()
include("${MODULE}")

# The child: read the one version and stop. Returning is the version accepted, which the parent counts as a miss.
if(DEFINED REFUSE)
    retropp_program_version("${REFUSE}" _code _short)
    return()
endif()

set(_misses "")

macro(_accepts _version _expected_code _expected_short)
    retropp_program_version("${_version}" _code _short)
    if(NOT _code STREQUAL "${_expected_code}" OR NOT _short STREQUAL "${_expected_short}")
        string(APPEND _misses "\n  ${_version} gave ${_code} and ${_short}; "
                              "expected ${_expected_code} and ${_expected_short}")
    endif()
endmacro()

macro(_refuses _version _named)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" "-DMODULE=${MODULE}" "-DREFUSE=${_version}" -P "${CMAKE_CURRENT_LIST_FILE}"
        RESULT_VARIABLE _result
        OUTPUT_VARIABLE _output
        ERROR_VARIABLE _output)
    # CMake wraps a message's lines, so the words are matched with every run of spaces and newlines as one space.
    string(REGEX REPLACE "[ \n]+" " " _output "${_output}")
    if(_result EQUAL 0)
        string(APPEND _misses "\n  \"${_version}\" was accepted")
    elseif(NOT _output MATCHES "${_named}")
        string(APPEND _misses "\n  \"${_version}\" was refused without the words \"${_named}\": ${_output}")
    endif()
endmacro()

_accepts(0.9.3         90300      0.9.3)
_accepts(0.9.3.1       90301      0.9.3)
_accepts(0.9.4         90400      0.9.4)
_accepts(1.2.0         1020000    1.2.0)
_accepts(0.1.0         10000      0.1.0)
_accepts(1             1000000    1.0.0)
_accepts(2099.99.99.99 2099999999 2099.99.99)

_refuses(2100.0.0  "major component of 2100")
_refuses(1.100.0   "minor component of 100")
_refuses(1.2.3.4.5 "not one to four whole numbers")
_refuses(""        "not one to four whole numbers")

if(_misses)
    message(FATAL_ERROR "program_version.cmake:${_misses}")
endif()
message(STATUS "program_version.cmake: 7 versions read, 4 refused")

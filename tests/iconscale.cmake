# The icon scaler reads a PNG and an ICNS file alike: cmake -DICONSCALE=<tool> -DFIXTURES=<dir> -DWORK=<dir>
# -P tests/iconscale.cmake.
#
# polyrhythm.icns carries the bytes of polyrhythm-1024.png as its largest rendition (ic10) beside a 128-pixel one
# (ic07) of the same picture with its two colors exchanged. The scaler reads the largest, so the PNG and the ICNS
# scaled to 120 pixels are one picture, written with the same bytes; a rendition made from ic07 differs.
# polyrhythm-no-png.icns holds no rendition stored as a PNG, and the scaler refuses it, naming the file. A rendition
# of another size, two renditions that differ, or a refusal that does not happen is a fatal error naming it.

cmake_minimum_required(VERSION 3.28)

foreach(_var ICONSCALE FIXTURES WORK)
    if(NOT DEFINED ${_var})
        message(FATAL_ERROR "iconscale.cmake: -D${_var}=… is required")
    endif()
endforeach()

file(MAKE_DIRECTORY "${WORK}")
set(_failures "")

# Scales <in> to 120 pixels into <WORK>/<out>, answering the exit status and what the scaler printed.
function(_scale _in _out _result_var _output_var)
    file(REMOVE "${WORK}/${_out}")
    execute_process(
        COMMAND "${ICONSCALE}" "${FIXTURES}/${_in}" 120 "${WORK}/${_out}"
        RESULT_VARIABLE _result
        OUTPUT_VARIABLE _output
        ERROR_VARIABLE _output)
    set(${_result_var} "${_result}" PARENT_SCOPE)
    set(${_output_var} "${_output}" PARENT_SCOPE)
endfunction()

foreach(_case "polyrhythm-1024.png;from_png.png" "polyrhythm.icns;from_icns.png")
    list(GET _case 0 _in)
    list(GET _case 1 _out)
    _scale("${_in}" "${_out}" _result _output)
    if(NOT _result EQUAL 0)
        string(APPEND _failures "\n  ${_in}: the scaler exited ${_result}: ${_output}")
        continue()
    endif()
    # The PNG signature, then the IHDR chunk: its length, its type, the width and the height, big-endian.
    file(READ "${WORK}/${_out}" _head HEX LIMIT 24)
    if(NOT _head MATCHES "^89504e470d0a1a0a0000000d49484452")
        string(APPEND _failures "\n  ${_in}: the rendition is not a PNG")
        continue()
    endif()
    string(SUBSTRING "${_head}" 32 8 _width)
    string(SUBSTRING "${_head}" 40 8 _height)
    math(EXPR _width "0x${_width}")
    math(EXPR _height "0x${_height}")
    if(NOT _width EQUAL 120 OR NOT _height EQUAL 120)
        string(APPEND _failures "\n  ${_in}: the rendition is ${_width} × ${_height}, not 120 × 120")
    endif()
endforeach()

if(NOT _failures)
    file(SHA256 "${WORK}/from_png.png" _from_png)
    file(SHA256 "${WORK}/from_icns.png" _from_icns)
    if(NOT _from_png STREQUAL _from_icns)
        string(APPEND _failures "\n  the ICNS's rendition differs from the PNG's (${_from_icns}, ${_from_png})")
    endif()
endif()

_scale(polyrhythm-no-png.icns from_no_png.png _result _output)
if(_result EQUAL 0)
    string(APPEND _failures "\n  polyrhythm-no-png.icns: the scaler accepted an ICNS with no PNG rendition")
elseif(NOT _output MATCHES "polyrhythm-no-png\\.icns")
    string(APPEND _failures "\n  polyrhythm-no-png.icns: the refusal does not name the file: ${_output}")
endif()

if(_failures)
    message(FATAL_ERROR "iconscale.cmake: ${ICONSCALE}${_failures}")
endif()
message(STATUS "iconscale.cmake: the PNG and the ICNS scale to one 120-pixel picture; an ICNS with no PNG is refused")

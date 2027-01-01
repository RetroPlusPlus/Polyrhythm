# The test program's app bundle carries its version and its home-screen icon: cmake -DPLUTIL=<plutil>
# -DBUNDLE=<app> -P tests/bundle_plist.cmake.
#
# The test program declares no VERSION, so it carries the engine's project version: 0.1.0 as
# CFBundleShortVersionString and its code, 10000, as CFBundleVersion. It declares APPLE_ICON, so the Info.plist names
# the home-screen icon's renditions by their base name — AppIcon60x60 for iPhone; AppIcon60x60, AppIcon76x76 and
# AppIcon83.5x83.5 for iPad — and the four files sit at the bundle's root at 120, 180, 152 and 167 pixels. Those
# files and the two plist dictionaries are the whole of the icon: an Assets.car in the bundle or a CFBundleIconName in
# the plist fails the row, as does a missing or wrong value, each named.

cmake_minimum_required(VERSION 3.28)

foreach(_var PLUTIL BUNDLE)
    if(NOT DEFINED ${_var})
        message(FATAL_ERROR "bundle_plist.cmake: -D${_var}=… is required")
    endif()
endforeach()

set(_plist "${BUNDLE}/Info.plist")
set(_failures "")

# The value at <key_path> in the Info.plist, as plutil prints it raw; <result_var> is plutil's exit status, not 0
# when the key is absent.
function(_extract _key_path _value_var _result_var)
    execute_process(
        COMMAND "${PLUTIL}" -extract "${_key_path}" raw -o - "${_plist}"
        RESULT_VARIABLE _result
        OUTPUT_VARIABLE _value
        ERROR_VARIABLE _errors
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    set(${_value_var} "${_value}" PARENT_SCOPE)
    set(${_result_var} "${_result}" PARENT_SCOPE)
endfunction()

foreach(_pair
        "CFBundleShortVersionString=0.1.0"
        "CFBundleVersion=10000"
        "CFBundleIcons.CFBundlePrimaryIcon.CFBundleIconFiles.0=AppIcon60x60"
        "CFBundleIcons~ipad.CFBundlePrimaryIcon.CFBundleIconFiles.0=AppIcon60x60"
        "CFBundleIcons~ipad.CFBundlePrimaryIcon.CFBundleIconFiles.1=AppIcon76x76"
        "CFBundleIcons~ipad.CFBundlePrimaryIcon.CFBundleIconFiles.2=AppIcon83.5x83.5")
    string(FIND "${_pair}" "=" _at)
    string(SUBSTRING "${_pair}" 0 ${_at} _key)
    math(EXPR _at "${_at} + 1")
    string(SUBSTRING "${_pair}" ${_at} -1 _expected)
    _extract("${_key}" _value _result)
    if(NOT _result EQUAL 0)
        string(APPEND _failures "\n  ${_key} is absent")
    elseif(NOT _value STREQUAL _expected)
        string(APPEND _failures "\n  ${_key} is '${_value}', not '${_expected}'")
    endif()
endforeach()
_extract(CFBundleIconName _value _result)
if(_result EQUAL 0)
    string(APPEND _failures "\n  the plist has a CFBundleIconName, '${_value}'")
endif()

foreach(_pair "AppIcon60x60@2x.png=120" "AppIcon60x60@3x.png=180" "AppIcon76x76@2x~ipad.png=152"
              "AppIcon83.5x83.5@2x~ipad.png=167")
    string(FIND "${_pair}" "=" _at)
    string(SUBSTRING "${_pair}" 0 ${_at} _file)
    math(EXPR _at "${_at} + 1")
    string(SUBSTRING "${_pair}" ${_at} -1 _size)
    if(NOT EXISTS "${BUNDLE}/${_file}")
        string(APPEND _failures "\n  ${_file} is not in the bundle")
        continue()
    endif()
    # The PNG signature, then the IHDR chunk: its length, its type, the width and the height, big-endian.
    file(READ "${BUNDLE}/${_file}" _head HEX LIMIT 24)
    if(NOT _head MATCHES "^89504e470d0a1a0a0000000d49484452")
        string(APPEND _failures "\n  ${_file} is not a PNG")
        continue()
    endif()
    string(SUBSTRING "${_head}" 32 8 _width)
    string(SUBSTRING "${_head}" 40 8 _height)
    math(EXPR _width "0x${_width}")
    math(EXPR _height "0x${_height}")
    if(NOT _width EQUAL _size OR NOT _height EQUAL _size)
        string(APPEND _failures "\n  ${_file} is ${_width} × ${_height}, not ${_size} × ${_size}")
    endif()
endforeach()
if(EXISTS "${BUNDLE}/Assets.car")
    string(APPEND _failures "\n  the bundle holds an Assets.car")
endif()

if(_failures)
    message(FATAL_ERROR "bundle_plist.cmake: ${BUNDLE}${_failures}")
endif()
message(STATUS "bundle_plist.cmake: ${BUNDLE} carries version 0.1.0 (10000) and the four home-screen renditions")

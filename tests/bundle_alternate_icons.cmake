# The test program's app bundle carries its named icons: cmake -DPLUTIL=<plutil> -DBUNDLE=<app>
# [-DPLAIN_BUNDLE=<app>] -P tests/bundle_alternate_icons.cmake.
#
# The test program declares two named icons, night and dawn. The Info.plist names each under CFBundleAlternateIcons in
# both icon dictionaries by its renditions' base names — AppIcon-night60x60 in CFBundleIcons; AppIcon-night60x60,
# AppIcon-night76x76 and AppIcon-night83.5x83.5 in CFBundleIcons~ipad; dawn's alike — and the eight files sit at the
# bundle's root at 120, 180, 152 and 167 pixels each. The bundle holds no Assets.car. PLAIN_BUNDLE, a program that
# declares no named icons, has no CFBundleAlternateIcons in either dictionary. A missing or wrong value fails the row,
# each named.

cmake_minimum_required(VERSION 3.28)

foreach(_var PLUTIL BUNDLE)
    if(NOT DEFINED ${_var})
        message(FATAL_ERROR "bundle_alternate_icons.cmake: -D${_var}=… is required")
    endif()
endforeach()

set(_failures "")

# The value at <key_path> in <bundle>'s Info.plist, as plutil prints it raw; <result_var> is plutil's exit status, not
# 0 when the key is absent.
function(_extract _bundle _key_path _value_var _result_var)
    execute_process(
        COMMAND "${PLUTIL}" -extract "${_key_path}" raw -o - "${_bundle}/Info.plist"
        RESULT_VARIABLE _result
        OUTPUT_VARIABLE _value
        ERROR_VARIABLE _errors
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    set(${_value_var} "${_value}" PARENT_SCOPE)
    set(${_result_var} "${_result}" PARENT_SCOPE)
endfunction()

foreach(_name night dawn)
    foreach(_pair
            "CFBundleIcons.CFBundleAlternateIcons.${_name}.CFBundleIconFiles.0=AppIcon-${_name}60x60"
            "CFBundleIcons~ipad.CFBundleAlternateIcons.${_name}.CFBundleIconFiles.0=AppIcon-${_name}60x60"
            "CFBundleIcons~ipad.CFBundleAlternateIcons.${_name}.CFBundleIconFiles.1=AppIcon-${_name}76x76"
            "CFBundleIcons~ipad.CFBundleAlternateIcons.${_name}.CFBundleIconFiles.2=AppIcon-${_name}83.5x83.5")
        string(FIND "${_pair}" "=" _at)
        string(SUBSTRING "${_pair}" 0 ${_at} _key)
        math(EXPR _at "${_at} + 1")
        string(SUBSTRING "${_pair}" ${_at} -1 _expected)
        _extract("${BUNDLE}" "${_key}" _value _result)
        if(NOT _result EQUAL 0)
            string(APPEND _failures "\n  ${_key} is absent")
        elseif(NOT _value STREQUAL _expected)
            string(APPEND _failures "\n  ${_key} is '${_value}', not '${_expected}'")
        endif()
    endforeach()

    foreach(_pair "AppIcon-${_name}60x60@2x.png=120" "AppIcon-${_name}60x60@3x.png=180"
                  "AppIcon-${_name}76x76@2x~ipad.png=152" "AppIcon-${_name}83.5x83.5@2x~ipad.png=167")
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
endforeach()
if(EXISTS "${BUNDLE}/Assets.car")
    string(APPEND _failures "\n  the bundle holds an Assets.car")
endif()

if(DEFINED PLAIN_BUNDLE)
    foreach(_key CFBundleIcons.CFBundleAlternateIcons CFBundleIcons~ipad.CFBundleAlternateIcons)
        _extract("${PLAIN_BUNDLE}" "${_key}" _value _result)
        if(_result EQUAL 0)
            string(APPEND _failures "\n  ${PLAIN_BUNDLE} has ${_key}")
        endif()
    endforeach()
endif()

if(_failures)
    message(FATAL_ERROR "bundle_alternate_icons.cmake: ${BUNDLE}${_failures}")
endif()
if(DEFINED PLAIN_BUNDLE)
    message(STATUS "bundle_alternate_icons.cmake: ${BUNDLE} names night and dawn and carries their eight renditions; "
                   "${PLAIN_BUNDLE} has no CFBundleAlternateIcons")
else()
    message(STATUS "bundle_alternate_icons.cmake: ${BUNDLE} names night and dawn and carries their eight renditions")
endif()

# The test program's APK carries its version and its icon: cmake -DAAPT2=<aapt2> -DAPK=<apk> -P tests/apk_badging.cmake.
#
# aapt2 dump badging prints what the built APK's manifest declares, the application's icon resolved for the newest
# platform; aapt2 dump resources prints every file each resource holds, by configuration. The test program declares
# no VERSION, so it carries the engine's project version, 0.1.0, whose code is 10000. It declares ICON, so its icon is
# the adaptive icon (mipmap-anydpi-v26), with the legacy launcher icon at each of the five densities for Android 7
# (aapt2 names their directories with -v4) and the adaptive icon's foreground at the same five. A line missing from
# either output is a fatal error naming it.

cmake_minimum_required(VERSION 3.28)

foreach(_var AAPT2 APK)
    if(NOT DEFINED ${_var})
        message(FATAL_ERROR "apk_badging.cmake: -D${_var}=… is required")
    endif()
endforeach()

set(_missing "")
macro(_requires _what _output)
    foreach(_expected ${ARGN})
        string(FIND "${_output}" "${_expected}" _at)
        if(_at EQUAL -1)
            string(APPEND _missing "\n  ${_what}: ${_expected}")
        endif()
    endforeach()
endmacro()

foreach(_dump badging resources)
    execute_process(
        COMMAND "${AAPT2}" dump ${_dump} "${APK}"
        RESULT_VARIABLE _result
        OUTPUT_VARIABLE _${_dump}
        ERROR_VARIABLE _errors)
    if(NOT _result EQUAL 0)
        message(FATAL_ERROR "apk_badging.cmake: aapt2 dump ${_dump} ${APK} exited ${_result}: ${_errors}")
    endif()
endforeach()

_requires(badging "${_badging}"
    "versionCode='10000' versionName='0.1.0'"
    "icon='res/mipmap-anydpi-v26/icon.xml'")
set(_resource_lines "(anydpi-v26) (file) res/mipmap-anydpi-v26/icon.xml type=XML")
foreach(_density mdpi hdpi xhdpi xxhdpi xxxhdpi)
    list(APPEND _resource_lines
        "(${_density}) (file) res/mipmap-${_density}-v4/icon.png type=PNG"
        "(${_density}) (file) res/drawable-${_density}-v4/icon_foreground.png type=PNG")
endforeach()
_requires(resources "${_resources}" ${_resource_lines})

if(_missing)
    message(FATAL_ERROR "apk_badging.cmake: ${APK} lacks${_missing}\n"
                        "aapt2 dump badging printed:\n${_badging}\naapt2 dump resources printed:\n${_resources}")
endif()
message(STATUS "apk_badging.cmake: ${APK} carries version 0.1.0 (10000), the adaptive icon and the five densities")

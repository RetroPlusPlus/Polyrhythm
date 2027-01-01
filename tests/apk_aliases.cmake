# The test program's APK carries its named icons: cmake -DAAPT2=<aapt2> -DAPK=<apk> [-DPLAIN_APK=<apk>]
# -P tests/apk_aliases.cmake.
#
# aapt2 dump xmltree prints the built APK's manifest element by element, and aapt2 dump resources every file each
# resource holds, by configuration. The test program declares two named icons, night and dawn, so its manifest carries
# IconActivity — shown with no window (Theme.NoDisplay, resource 0x01030055), left out of the recent apps, kept in no
# history — and three activity aliases targeting it, each with the launcher filter: org.retropp.tests.ProgramIcon,
# enabled, and ProgramIcon_night and ProgramIcon_dawn, disabled; MainActivity carries no launcher filter. Its
# resources hold each named icon's launcher icon at the five densities (aapt2 names their directories with -v4) and as
# an adaptive icon (mipmap-anydpi-v26), and its adaptive foreground at the five. PLAIN_APK, a program that declares no
# named icons, carries no alias and the launcher filter on MainActivity. A line missing or present against this is a
# fatal error naming it.

cmake_minimum_required(VERSION 3.28)

foreach(_var AAPT2 APK)
    if(NOT DEFINED ${_var})
        message(FATAL_ERROR "apk_aliases.cmake: -D${_var}=… is required")
    endif()
endforeach()

function(_dump _out _apk)
    execute_process(
        COMMAND "${AAPT2}" dump ${ARGN} "${_apk}"
        RESULT_VARIABLE _result
        OUTPUT_VARIABLE _output
        ERROR_VARIABLE _errors)
    if(NOT _result EQUAL 0)
        message(FATAL_ERROR "apk_aliases.cmake: aapt2 dump ${ARGN} ${_apk} exited ${_result}: ${_errors}")
    endif()
    set(${_out} "${_output}" PARENT_SCOPE)
endfunction()

# The manifest's activity and alias elements, each one's lines from its "E:" line to the next element at its depth
# joined by spaces, as a list; a semicolon in a line reads as a comma.
function(_elements _out _xmltree)
    string(REPLACE ";" "," _xmltree "${_xmltree}")
    string(REPLACE "\n" ";" _lines "${_xmltree}")
    set(_elements "")
    set(_current "")
    foreach(_line IN LISTS _lines)
        if(_line MATCHES "^          E: ")
            if(_current)
                list(APPEND _elements "${_current}")
            endif()
            set(_current "")
            if(_line MATCHES "^          E: activity")
                set(_current "${_line}")
            endif()
        elseif(_current)
            string(APPEND _current " ${_line}")
        endif()
    endforeach()
    if(_current)
        list(APPEND _elements "${_current}")
    endif()
    set(${_out} "${_elements}" PARENT_SCOPE)
endfunction()

set(_misses "")

# The element whose android:name is `_name`; a miss when none is.
function(_element _out _elements _name)
    foreach(_element IN LISTS _elements)
        string(FIND "${_element}" "android:name(0x01010003)=\"${_name}\"" _at)
        if(NOT _at EQUAL -1)
            set(${_out} "${_element}" PARENT_SCOPE)
            return()
        endif()
    endforeach()
    set(${_out} "" PARENT_SCOPE)
endfunction()

macro(_has _what _text)
    foreach(_expected ${ARGN})
        string(FIND "${_text}" "${_expected}" _at)
        if(_at EQUAL -1)
            string(APPEND _misses "\n  ${_what} lacks ${_expected}")
        endif()
    endforeach()
endmacro()

macro(_lacks _what _text)
    foreach(_unexpected ${ARGN})
        string(FIND "${_text}" "${_unexpected}" _at)
        if(NOT _at EQUAL -1)
            string(APPEND _misses "\n  ${_what} carries ${_unexpected}")
        endif()
    endforeach()
endmacro()

set(_main     "android.intent.action.MAIN")
set(_launcher "android.intent.category.LAUNCHER")
set(_target   "targetActivity(0x01010202)=\"org.retropp.tests.IconActivity\"")

_dump(_xmltree "${APK}" xmltree --file AndroidManifest.xml)
_elements(_all "${_xmltree}")

_element(_activity "${_all}" "org.retropp.tests.MainActivity")
if(NOT _activity)
    string(APPEND _misses "\n  no element MainActivity")
endif()
_lacks(MainActivity "${_activity}" "${_launcher}")

_element(_launch "${_all}" "org.retropp.tests.IconActivity")
if(NOT _launch)
    string(APPEND _misses "\n  no element IconActivity")
endif()
_has(IconActivity "${_launch}" "E: activity (" "theme(0x01010000)=@0x01030055" "excludeFromRecents(0x01010017)=true"
     "noHistory(0x0101022d)=true")

set(_aliases ProgramIcon ProgramIcon_night ProgramIcon_dawn)
set(_enabled_states true false false)
foreach(_alias _enabled IN ZIP_LISTS _aliases _enabled_states)
    _element(_element "${_all}" "org.retropp.tests.${_alias}")
    if(NOT _element)
        string(APPEND _misses "\n  no element ${_alias}")
    endif()
    _has(${_alias} "${_element}" "E: activity-alias (" "enabled(0x0101000e)=${_enabled}" "${_target}" "${_main}"
         "${_launcher}")
endforeach()

_dump(_resources "${APK}" resources)
set(_resource_lines "")
foreach(_name night dawn)
    list(APPEND _resource_lines "(anydpi-v26) (file) res/mipmap-anydpi-v26/icon_${_name}.xml type=XML")
    foreach(_density mdpi hdpi xhdpi xxhdpi xxxhdpi)
        list(APPEND _resource_lines
            "(${_density}) (file) res/mipmap-${_density}-v4/icon_${_name}.png type=PNG"
            "(${_density}) (file) res/drawable-${_density}-v4/icon_${_name}_foreground.png type=PNG")
    endforeach()
endforeach()
_has(resources "${_resources}" ${_resource_lines})

if(DEFINED PLAIN_APK)
    _dump(_plain "${PLAIN_APK}" xmltree --file AndroidManifest.xml)
    _lacks("${PLAIN_APK}" "${_plain}" "activity-alias" "IconActivity")
    _has("${PLAIN_APK}" "${_plain}" "${_launcher}")
endif()

if(_misses)
    message(FATAL_ERROR "apk_aliases.cmake: ${APK}:${_misses}\naapt2 dump xmltree printed:\n${_xmltree}")
endif()
if(DEFINED PLAIN_APK)
    message(STATUS "apk_aliases.cmake: ${APK} carries IconActivity, the three aliases and both named icons' "
                   "resources; ${PLAIN_APK} carries no alias")
else()
    message(STATUS "apk_aliases.cmake: ${APK} carries IconActivity, the three aliases and both named icons' "
                   "resources; no program without named icons was given")
endif()

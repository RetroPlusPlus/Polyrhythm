# Running a program on the connected Android device or emulator, the way a desktop test runs an executable.
#
# Run as: cmake -DADB=<adb> -DAPK=<apk> -DPACKAGE=<id> [-DARGS=<a;b;…>] [-DFORWARD_ENV=<NAME;…>] [-DLOG=<file>]
#               -P cmake/android/RunOnDevice.cmake
#
# In order:
#   1. adb install -r installs the APK and ends a running copy of the program. A copy on the device signed with
#      another key — one another build tree's debug keystore signed — is an update Android refuses, so that copy
#      is uninstalled and the APK installed in its place;
#   2. the system log is given a 64 MB ring and cleared;
#   3. the program's activity starts with ARGS as the intent's "args" array, which main(argc, argv) receives;
#      an argument may not hold a comma. Each variable FORWARD_ENV names that is set here goes ahead of them
#      as --env NAME=VALUE;
#   4. the log is read every 200 ms until the platform's entry logs "main returned <N>" under the tag "retropp".
#      A process that ends with no such line did not return from main: the crash log is printed and the
#      script exits 1;
#   5. what the program printed — the log's "stdout" and "stderr" lines, in order — is printed here and
#      written to LOG, and the script exits with N, so a skip (77), a pass (0) and a failure read as they do
#      for an executable.
# retropp_add_program_test writes this line for every program's test row on Android. Exiting with the
# program's own status takes cmake_language(EXIT), so this script needs CMake 3.29 or later.

cmake_minimum_required(VERSION 3.29)

foreach(_required ADB APK PACKAGE)
    if(NOT DEFINED ${_required} OR "${${_required}}" STREQUAL "")
        message(FATAL_ERROR "RunOnDevice.cmake: -D${_required}=<value> is required")
    endif()
endforeach()

# Runs adb with the given arguments; a failure stops the script with adb's own output.
function(_retropp_adb _out)
    execute_process(COMMAND "${ADB}" ${ARGN}
                    RESULT_VARIABLE _result OUTPUT_VARIABLE _output ERROR_VARIABLE _output)
    if(NOT _result EQUAL 0)
        string(REPLACE ";" " " _shown "${ARGN}")
        message(FATAL_ERROR "RunOnDevice.cmake: adb ${_shown} failed (${_result}):\n${_output}")
    endif()
    set(${_out} "${_output}" PARENT_SCOPE)
endfunction()

# The log's lines under the given tags, as the program wrote them, without logcat's buffer dividers.
function(_retropp_log_lines _out)
    set(_specs "")
    foreach(_tag IN LISTS ARGN)
        list(APPEND _specs "${_tag}:*")
    endforeach()
    _retropp_adb(_text logcat -d -v raw -s ${_specs})
    string(REGEX REPLACE "(^|\n)--------- beginning of [a-z]+\n" "\\1" _text "${_text}")
    set(${_out} "${_text}" PARENT_SCOPE)
endfunction()

# Prints what the program wrote and keeps it in LOG.
function(_retropp_report_output)
    _retropp_log_lines(_text stdout stderr)
    if(LOG)
        get_filename_component(_dir "${LOG}" DIRECTORY)
        file(MAKE_DIRECTORY "${_dir}")
        file(WRITE "${LOG}" "${_text}")
        execute_process(COMMAND "${CMAKE_COMMAND}" -E cat "${LOG}")
    else()
        execute_process(COMMAND "${CMAKE_COMMAND}" -E echo_append "${_text}")
    endif()
endfunction()

# 1–2.
execute_process(COMMAND "${ADB}" install -r "${APK}"
                RESULT_VARIABLE _installed OUTPUT_VARIABLE _install_output ERROR_VARIABLE _install_output)
if(NOT _installed EQUAL 0)
    if(NOT _install_output MATCHES "INSTALL_FAILED_UPDATE_INCOMPATIBLE")
        message(FATAL_ERROR "RunOnDevice.cmake: adb install -r ${APK} failed (${_installed}):\n${_install_output}")
    endif()
    _retropp_adb(_ignored uninstall "${PACKAGE}")
    _retropp_adb(_ignored install -r "${APK}")
endif()
_retropp_adb(_ignored logcat -G 64M)
_retropp_adb(_ignored logcat -c)

# 3. The arguments, joined with commas for am's --esa and single-quoted for the device's shell, which adb
# hands the command line to. am splits the array at every comma and keeps the backslash of an escaped one,
# so an argument that holds a comma cannot reach main as written, and stops the script.
set(_args "")
foreach(_name IN LISTS FORWARD_ENV)
    if(DEFINED ENV{${_name}})
        list(APPEND _args "--env" "${_name}=$ENV{${_name}}")
    endif()
endforeach()
list(APPEND _args ${ARGS})
set(_start shell am start -W -n "${PACKAGE}/.MainActivity")
if(_args)
    foreach(_arg IN LISTS _args)
        if(_arg MATCHES ",")
            message(FATAL_ERROR "RunOnDevice.cmake: the argument '${_arg}' holds a comma, which am's --esa "
                                "splits the arguments at")
        endif()
    endforeach()
    list(JOIN _args "," _joined)
    string(REPLACE "'" "'\\''" _joined "${_joined}")
    list(APPEND _start --esa args "'${_joined}'")
endif()
_retropp_adb(_started ${_start})
if(_started MATCHES "Error")
    message(FATAL_ERROR "RunOnDevice.cmake: the activity did not start:\n${_started}")
endif()

# 4.
while(TRUE)
    _retropp_log_lines(_status retropp)
    if(_status MATCHES "main returned (-?[0-9]+)")
        set(_code "${CMAKE_MATCH_1}")
        break()
    endif()
    execute_process(COMMAND "${ADB}" shell pidof "${PACKAGE}" OUTPUT_VARIABLE _pid ERROR_QUIET)
    string(STRIP "${_pid}" _pid)
    if(_pid STREQUAL "")
        # The line is logged before the process can end, so a second read settles a run that ended between
        # the two.
        _retropp_log_lines(_status retropp)
        if(_status MATCHES "main returned (-?[0-9]+)")
            set(_code "${CMAKE_MATCH_1}")
            break()
        endif()
        _retropp_report_output()
        _retropp_adb(_crash logcat -d -b crash)
        message("${_crash}")
        message(FATAL_ERROR "RunOnDevice.cmake: ${PACKAGE} ended without returning from main")
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 0.2)
endwhile()

# 5.
_retropp_report_output()
cmake_language(EXIT ${_code})

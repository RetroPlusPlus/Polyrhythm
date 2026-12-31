# retropp_program_version(<version> <code_var> <short_var>): reads a program's version, one to four whole numbers
# separated by periods (major[.minor[.patch[.tweak]]]), an absent component 0. <code_var> is set to the version as one
# whole number, major × 1000000 + minor × 10000 + patch × 100 + tweak, which grows with every later version and is the
# APK's versionCode; <short_var> to major.minor.patch. Major is 0 to 2099 and minor, patch and tweak are 0 to 99, so
# every code is below 2100000000, the largest versionCode Google Play accepts. A version of another shape, or with a
# component past its bound, stops the configure with a message naming what it found. retropp_add_program reads its
# VERSION through this function.
function(retropp_program_version _version _code_var _short_var)
    if(NOT _version MATCHES "^([0-9]+)(\\.([0-9]+))?(\\.([0-9]+))?(\\.([0-9]+))?$")
        message(FATAL_ERROR "VERSION \"${_version}\" is not one to four whole numbers separated by periods, "
                            "major[.minor[.patch[.tweak]]]")
    endif()
    set(_major "${CMAKE_MATCH_1}")
    set(_minor "${CMAKE_MATCH_3}")
    set(_patch "${CMAKE_MATCH_5}")
    set(_tweak "${CMAKE_MATCH_7}")
    set(_names major minor patch tweak)
    set(_bounds 2099 99 99 99)
    foreach(_name _bound IN ZIP_LISTS _names _bounds)
        if("${_${_name}}" STREQUAL "")
            set(_${_name} 0)
        endif()
        # A leading zero is dropped, so 01 reads as 1.
        string(REGEX REPLACE "^0+([0-9])" "\\1" _${_name} "${_${_name}}")
        if(_${_name} GREATER _bound)
            message(FATAL_ERROR "VERSION ${_version} has a ${_name} component of ${_${_name}}; "
                                "the ${_name} component is 0 to ${_bound}")
        endif()
    endforeach()
    math(EXPR _code "${_major} * 1000000 + ${_minor} * 10000 + ${_patch} * 100 + ${_tweak}")
    set(${_code_var} "${_code}" PARENT_SCOPE)
    set(${_short_var} "${_major}.${_minor}.${_patch}" PARENT_SCOPE)
endfunction()

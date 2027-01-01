# retropp_alternate_icon_names(<target> <keyword> <out_var> <path>…): the names of the icons a program declares as
# <keyword> <path>… (retropp_add_program's ALTERNATE_ICONS and APPLE_ALTERNATE_ICONS), in the order given. An icon's
# name is its file's name without the extension: art/night.png names night. A name is lowercase letters, digits and
# underscores, beginning with a letter — the rule of an Android resource name, the strictest of the places the name is
# written — and each file names its own icon; the configure stops, naming the file, for a name outside the rule and
# for two files with one name. The paths are read as names alone, so a file need not exist for its name to be read.
function(retropp_alternate_icon_names _target _keyword _out_var)
    set(_names "")
    set(_files "")
    foreach(_given IN LISTS ARGN)
        get_filename_component(_name "${_given}" NAME_WE)
        if(NOT _name MATCHES "^[a-z][a-z0-9_]*$")
            message(FATAL_ERROR "retropp_add_program(${_target}): ${_keyword} ${_given} names an icon ${_name}; a name "
                                "is lowercase letters, digits and underscores, beginning with a letter")
        endif()
        list(FIND _names "${_name}" _index)
        if(NOT _index EQUAL -1)
            list(GET _files ${_index} _first)
            message(FATAL_ERROR "retropp_add_program(${_target}): ${_keyword} ${_first} and ${_given} both name "
                                "${_name}; each icon has its own name")
        endif()
        list(APPEND _names "${_name}")
        list(APPEND _files "${_given}")
    endforeach()
    set(${_out_var} "${_names}" PARENT_SCOPE)
endfunction()

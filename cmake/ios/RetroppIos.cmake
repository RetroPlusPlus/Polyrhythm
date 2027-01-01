# Building an iOS program's app bundle.
#
# Included once by the engine's CMakeLists.txt on an iOS configure, for a device (CMAKE_OSX_SYSROOT iphoneos) or
# the Simulator (iphonesimulator). On inclusion it reads the SDK the sysroot names — RETROPP_IOS_SDK, iphoneos or
# iphonesimulator, and its version — and finds xcrun, codesign, security, openssl and plutil. A device build
# resolves what a development signature takes, and the configure prints each resolved value:
#   RETROPP_IOS_TEAM                  the Apple Developer team the development certificate and provisioning
#                                     profile belong to; required.
#   RETROPP_IOS_SIGNING_IDENTITY      the codesign identity; when empty, the keychain's valid "Apple Development"
#                                     identity whose certificate names the team as its organizational unit.
#   RETROPP_IOS_PROVISIONING_PROFILE  the profile each bundle embeds; when empty, the newest profile under
#                                     ~/Library/Developer/Xcode/UserData/Provisioning Profiles that belongs to the
#                                     team and covers every application identifier of the team's (<team>.*) or
#                                     of a prefix of it (<team>.<prefix>.*).
#   RETROPP_IOS_DEVICE                the device install-<target> and start-<target> reach, as
#                                     `xcrun devicectl list devices` prints its identifier or name.
# A missing piece stops the configure, naming it. A Simulator build takes none of them: its bundles are signed ad
# hoc, and install-<target> and start-<target> reach the Simulator device that is booted.
#
# retropp_ios_bundle(<target> PACKAGE <id> LABEL <text>), which retropp_add_program calls for every program on
# iOS, makes the program's executable an app bundle, reading the version and the icons from the target's properties:
#   1. the Info.plist is written from Info.plist.in beside this file: PACKAGE is the bundle identifier, LABEL the
#      name the home screen shows, RETROPP_VERSION_SHORT the CFBundleShortVersionString and RETROPP_VERSION_CODE the
#      CFBundleVersion, the deployment target the minimum iOS, and the program runs on iPhone and iPad in every
#      orientation; it carries the sentence iOS shows when the program first reaches the local network, and with an
#      icon it names the home-screen icon's renditions in CFBundleIcons and CFBundleIcons~ipad, each dictionary naming
#      the renditions of every named icon under CFBundleAlternateIcons, keyed by the icon's name;
#   2. with an icon — the target's RETROPP_APPLE_ICON, or its RETROPP_ICON where that is absent — retropp-iconscale
#      scales it into the home-screen icon's four renditions, AppIcon60x60@2x.png (120 pixels) and
#      AppIcon60x60@3x.png (180) for iPhone and AppIcon76x76@2x~ipad.png (152) and AppIcon83.5x83.5@2x~ipad.png
#      (167) for iPad, and each named icon — the target's RETROPP_ALTERNATE_ICONS, a RETROPP_APPLE_ALTERNATE_ICONS
#      file standing in for the one of its name — into four of its own, AppIcon-<name>60x60@2x.png and the rest; all
#      are copied after the link to the bundle's root beside the executable, and the system makes every smaller size
#      from them;
#   3. once every other step after the program's link has run, the asset copies among them, the bundle is signed:
#      ad hoc for the Simulator; for a device, the profile goes in as embedded.mobileprovision, the bundle is
#      signed with the identity and the entitlements written from Entitlements.plist.in (the application
#      identifier <team>.<PACKAGE>, the team, and get-task-allow, which lets a debugger attach), and the signature
#      is verified.
# Beside it, install-<target> installs the bundle — xcrun devicectl device install app on a device, xcrun simctl
# install on the Simulator — and start-<target> starts it by its bundle identifier, with the program's console
# attached until it ends.

foreach(_tool xcrun codesign security openssl plutil)
    string(TOUPPER "${_tool}" _tool_var)
    find_program(RETROPP_IOS_${_tool_var} ${_tool})
    if(NOT RETROPP_IOS_${_tool_var})
        message(FATAL_ERROR "The iOS build needs ${_tool}, which comes with Xcode and macOS.")
    endif()
endforeach()

# The SDK the sysroot names: CMAKE_OSX_SYSROOT is the SDK's name (iphoneos) or its path (…/iPhoneOS27.3.sdk).
get_filename_component(_retropp_ios_sdk "${CMAKE_OSX_SYSROOT}" NAME_WE)
string(REGEX REPLACE "[0-9.]+$" "" _retropp_ios_sdk "${_retropp_ios_sdk}")
string(TOLOWER "${_retropp_ios_sdk}" _retropp_ios_sdk)
if(_retropp_ios_sdk STREQUAL "iphoneos")
    set(RETROPP_IOS_PLATFORM "iPhoneOS" CACHE INTERNAL "The bundle's supported platform")
elseif(_retropp_ios_sdk STREQUAL "iphonesimulator")
    set(RETROPP_IOS_PLATFORM "iPhoneSimulator" CACHE INTERNAL "The bundle's supported platform")
else()
    message(FATAL_ERROR "Polyrhythm on iOS builds for a device or the Simulator: configure with "
                        "-DCMAKE_OSX_SYSROOT=iphoneos or -DCMAKE_OSX_SYSROOT=iphonesimulator.")
endif()
set(RETROPP_IOS_SDK "${_retropp_ios_sdk}" CACHE INTERNAL "The iOS SDK the build compiles against")
execute_process(COMMAND "${RETROPP_IOS_XCRUN}" --sdk "${RETROPP_IOS_SDK}" --show-sdk-version
                OUTPUT_VARIABLE _retropp_ios_sdk_version OUTPUT_STRIP_TRAILING_WHITESPACE
                RESULT_VARIABLE _retropp_ios_rc ERROR_QUIET)
if(NOT _retropp_ios_rc EQUAL 0)
    message(FATAL_ERROR "xcrun cannot find the ${RETROPP_IOS_SDK} SDK; it comes with Xcode.")
endif()
set(RETROPP_IOS_SDK_VERSION "${_retropp_ios_sdk_version}" CACHE INTERNAL "The iOS SDK's version")
set(RETROPP_IOS_TEMPLATE_DIR "${CMAKE_CURRENT_LIST_DIR}" CACHE INTERNAL "The app bundle templates")
message(STATUS "iOS SDK: ${RETROPP_IOS_SDK} ${RETROPP_IOS_SDK_VERSION}")

set(RETROPP_IOS_DEVICE "" CACHE STRING
    "The device install-<target> and start-<target> reach, as `xcrun devicectl list devices` prints it")

if(RETROPP_IOS_SDK STREQUAL "iphoneos")
    set(RETROPP_IOS_TEAM "" CACHE STRING
        "The Apple Developer team the development certificate and provisioning profile belong to")
    set(RETROPP_IOS_SIGNING_IDENTITY "" CACHE STRING
        "The codesign identity; empty finds the Apple Development identity of RETROPP_IOS_TEAM")
    set(RETROPP_IOS_PROVISIONING_PROFILE "" CACHE FILEPATH
        "The provisioning profile each bundle embeds; empty finds the newest development profile of RETROPP_IOS_TEAM")
    if(NOT RETROPP_IOS_TEAM)
        message(FATAL_ERROR "The iOS device build needs RETROPP_IOS_TEAM: the Apple Developer team the development "
                            "certificate and provisioning profile belong to (-DRETROPP_IOS_TEAM=<team>).")
    endif()

    # The identity: each valid codesigning identity named "Apple Development: …", kept when its certificate's
    # subject names the team as its organizational unit.
    if(NOT RETROPP_IOS_SIGNING_IDENTITY)
        execute_process(COMMAND "${RETROPP_IOS_SECURITY}" find-identity -v -p codesigning
                        OUTPUT_VARIABLE _retropp_ios_identities ERROR_QUIET)
        string(REGEX MATCHALL "\"Apple Development: [^\"]+\"" _retropp_ios_names "${_retropp_ios_identities}")
        set(_retropp_ios_found "")
        foreach(_quoted IN LISTS _retropp_ios_names)
            string(REPLACE "\"" "" _name "${_quoted}")
            execute_process(COMMAND "${RETROPP_IOS_SECURITY}" find-certificate -c "${_name}" -p
                            COMMAND "${RETROPP_IOS_OPENSSL}" x509 -noout -subject
                            OUTPUT_VARIABLE _subject ERROR_QUIET)
            if(_subject MATCHES "OU *= *${RETROPP_IOS_TEAM}([,/ \n]|$)")
                set(_retropp_ios_found "${_name}")
                break()
            endif()
        endforeach()
        if(NOT _retropp_ios_found)
            string(REPLACE ";" ", " _retropp_ios_listed "${_retropp_ios_names}")
            message(FATAL_ERROR "No Apple Development identity in the keychain belongs to the team "
                                "${RETROPP_IOS_TEAM}. The identities found: ${_retropp_ios_listed}. Xcode makes one "
                                "when it signs any app of yours for a device with automatic signing.")
        endif()
    else()
        set(_retropp_ios_found "${RETROPP_IOS_SIGNING_IDENTITY}")
    endif()
    set(RETROPP_IOS_IDENTITY_IN_USE "${_retropp_ios_found}" CACHE INTERNAL
        "The identity a device bundle is signed with")

    # The profile: each installed profile, decoded, kept when it belongs to the team and its application
    # identifier ends in a wildcard under the team's prefix; the newest of those.
    if(NOT RETROPP_IOS_PROVISIONING_PROFILE)
        file(GLOB _retropp_ios_profiles
             "$ENV{HOME}/Library/Developer/Xcode/UserData/Provisioning Profiles/*.mobileprovision")
        set(_retropp_ios_decoded "${CMAKE_BINARY_DIR}/ios/profile.plist")
        file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/ios")
        set(_retropp_ios_newest "")
        set(_retropp_ios_newest_time "")
        foreach(_profile IN LISTS _retropp_ios_profiles)
            execute_process(COMMAND "${RETROPP_IOS_SECURITY}" cms -D -i "${_profile}"
                            OUTPUT_FILE "${_retropp_ios_decoded}" RESULT_VARIABLE _rc ERROR_QUIET)
            if(NOT _rc EQUAL 0)
                continue()
            endif()
            execute_process(COMMAND "${RETROPP_IOS_PLUTIL}" -extract TeamIdentifier json -o - "${_retropp_ios_decoded}"
                            OUTPUT_VARIABLE _teams ERROR_QUIET)
            execute_process(COMMAND "${RETROPP_IOS_PLUTIL}" -extract Entitlements.application-identifier raw -o -
                                    "${_retropp_ios_decoded}"
                            OUTPUT_VARIABLE _app_id OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
            if(NOT _teams MATCHES "\"${RETROPP_IOS_TEAM}\"")
                continue()
            endif()
            if(NOT _app_id MATCHES "^${RETROPP_IOS_TEAM}\\.(.*\\.)?\\*$")
                continue()
            endif()
            file(TIMESTAMP "${_profile}" _time "%Y%m%d%H%M%S" UTC)
            if(_time STRGREATER _retropp_ios_newest_time)
                set(_retropp_ios_newest "${_profile}")
                set(_retropp_ios_newest_time "${_time}")
            endif()
        endforeach()
        file(REMOVE "${_retropp_ios_decoded}")
        if(NOT _retropp_ios_newest)
            message(FATAL_ERROR "No development provisioning profile of the team ${RETROPP_IOS_TEAM} is installed. "
                                "The build needs one that covers the device; Xcode makes one when it signs any app "
                                "of yours for the device with automatic signing.")
        endif()
    else()
        set(_retropp_ios_newest "${RETROPP_IOS_PROVISIONING_PROFILE}")
    endif()
    set(RETROPP_IOS_PROFILE_IN_USE "${_retropp_ios_newest}" CACHE INTERNAL "The profile a device bundle embeds")

    message(STATUS "iOS team: ${RETROPP_IOS_TEAM}")
    message(STATUS "iOS signing identity: ${RETROPP_IOS_IDENTITY_IN_USE}")
    message(STATUS "iOS provisioning profile: ${RETROPP_IOS_PROFILE_IN_USE}")
    message(STATUS "iOS device: ${RETROPP_IOS_DEVICE}")
endif()

# Characters an XML string reads specially, escaped so a LABEL is shown as written.
function(_retropp_ios_xml_string _out _text)
    string(REPLACE "&" "&amp;" _text "${_text}")
    string(REPLACE "<" "&lt;" _text "${_text}")
    string(REPLACE ">" "&gt;" _text "${_text}")
    set(${_out} "${_text}" PARENT_SCOPE)
endfunction()

# The signature, the last step after a program's link: scheduled by retropp_ios_bundle for the end of the
# directory that declares the program, so it is added after every other step the directory adds there.
function(_retropp_ios_sign _target _entitlements)
    if(RETROPP_IOS_SDK STREQUAL "iphoneos")
        add_custom_command(TARGET ${_target} POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy "${RETROPP_IOS_PROFILE_IN_USE}"
                    "$<TARGET_BUNDLE_DIR:${_target}>/embedded.mobileprovision"
            COMMAND "${RETROPP_IOS_CODESIGN}" --force --sign "${RETROPP_IOS_IDENTITY_IN_USE}"
                    --entitlements "${_entitlements}" --timestamp=none "$<TARGET_BUNDLE_DIR:${_target}>"
            COMMAND "${RETROPP_IOS_CODESIGN}" --verify --strict "$<TARGET_BUNDLE_DIR:${_target}>"
            COMMENT "Signing ${_target}'s app bundle"
            VERBATIM)
    else()
        add_custom_command(TARGET ${_target} POST_BUILD
            COMMAND "${RETROPP_IOS_CODESIGN}" --force --sign - "$<TARGET_BUNDLE_DIR:${_target}>"
            COMMENT "Signing ${_target}'s app bundle for the Simulator"
            VERBATIM)
    endif()
endfunction()

function(retropp_ios_bundle _target)
    cmake_parse_arguments(PARSE_ARGV 1 _ios "" "PACKAGE;LABEL" "")
    set(PACKAGE     "${_ios_PACKAGE}")
    set(PLATFORM    "${RETROPP_IOS_PLATFORM}")
    set(SDK         "${RETROPP_IOS_SDK}")
    set(SDK_VERSION "${RETROPP_IOS_SDK_VERSION}")
    set(MINIMUM_OS  "${CMAKE_OSX_DEPLOYMENT_TARGET}")
    set(TEAM        "${RETROPP_IOS_TEAM}")
    _retropp_ios_xml_string(LABEL "${_ios_LABEL}")
    get_target_property(VERSION_SHORT ${_target} RETROPP_VERSION_SHORT)
    get_target_property(VERSION_CODE ${_target} RETROPP_VERSION_CODE)
    get_target_property(_icon ${_target} RETROPP_APPLE_ICON)
    if(NOT _icon)
        get_target_property(_icon ${_target} RETROPP_ICON)
    endif()
    # The named icons, each <name>=<file>: the target's RETROPP_ALTERNATE_ICONS, a file of RETROPP_APPLE_ALTERNATE_ICONS
    # standing in for the one of its name. ALTERNATE_ICONS needs ICON, so a program with named icons has an icon.
    get_target_property(_alternates ${_target} RETROPP_ALTERNATE_ICONS)
    if(NOT _alternates)
        set(_alternates "")
    endif()
    get_target_property(_apple_alternates ${_target} RETROPP_APPLE_ALTERNATE_ICONS)
    if(NOT _apple_alternates)
        set(_apple_alternates "")
    endif()

    set(_root "${CMAKE_BINARY_DIR}/ios/${_target}")
    # The home-screen icon's renditions, made before the link and copied to the bundle's root after it; a changed
    # rendition links the program again, so the copy and the signature run again.
    set(ICON_KEYS "")
    if(_icon)
        retropp_iconscale(_scale _scale_dep)
        set(_icons "${_root}/icons")
        file(MAKE_DIRECTORY "${_icons}")
        set(_renditions "")
        set(_names AppIcon60x60@2x.png AppIcon60x60@3x.png AppIcon76x76@2x~ipad.png AppIcon83.5x83.5@2x~ipad.png)
        set(_sizes 120 180 152 167)
        foreach(_file _size IN ZIP_LISTS _names _sizes)
            add_custom_command(OUTPUT "${_icons}/${_file}"
                COMMAND ${_scale} "${_icon}" ${_size} "${_icons}/${_file}"
                DEPENDS "${_icon}" ${_scale_dep}
                COMMENT "Scaling ${_target}'s home-screen icon to ${_size} pixels"
                VERBATIM)
            list(APPEND _renditions "${_icons}/${_file}")
        endforeach()
        # Each named icon's four renditions, AppIcon-<name>60x60@2x.png and the rest, and its entry in the two
        # CFBundleAlternateIcons dictionaries.
        set(_alternate_keys "")
        set(_alternate_keys_ipad "")
        foreach(_entry IN LISTS _alternates)
            string(REGEX REPLACE "=.*$" "" _name "${_entry}")
            string(REGEX REPLACE "^[^=]*=" "" _source "${_entry}")
            foreach(_apple IN LISTS _apple_alternates)
                if(_apple MATCHES "^${_name}=(.*)$")
                    set(_source "${CMAKE_MATCH_1}")
                endif()
            endforeach()
            foreach(_file _size IN ZIP_LISTS _names _sizes)
                string(REPLACE "AppIcon" "AppIcon-${_name}" _named_file "${_file}")
                add_custom_command(OUTPUT "${_icons}/${_named_file}"
                    COMMAND ${_scale} "${_source}" ${_size} "${_icons}/${_named_file}"
                    DEPENDS "${_source}" ${_scale_dep}
                    COMMENT "Scaling ${_target}'s icon ${_name} to ${_size} pixels"
                    VERBATIM)
                list(APPEND _renditions "${_icons}/${_named_file}")
            endforeach()
            string(CONCAT _alternate_keys "${_alternate_keys}"
                "\n      <key>${_name}</key>"
                "\n      <dict>"
                "\n        <key>CFBundleIconFiles</key>"
                "\n        <array><string>AppIcon-${_name}60x60</string></array>"
                "\n      </dict>")
            string(CONCAT _alternate_keys_ipad "${_alternate_keys_ipad}"
                "\n      <key>${_name}</key>"
                "\n      <dict>"
                "\n        <key>CFBundleIconFiles</key>"
                "\n        <array><string>AppIcon-${_name}60x60</string><string>AppIcon-${_name}76x76</string>"
                "<string>AppIcon-${_name}83.5x83.5</string></array>"
                "\n      </dict>")
        endforeach()
        if(_alternates)
            string(CONCAT _alternate_keys
                "\n    <key>CFBundleAlternateIcons</key>"
                "\n    <dict>${_alternate_keys}"
                "\n    </dict>")
            string(CONCAT _alternate_keys_ipad
                "\n    <key>CFBundleAlternateIcons</key>"
                "\n    <dict>${_alternate_keys_ipad}"
                "\n    </dict>")
        endif()
        target_sources(${_target} PRIVATE ${_renditions})
        set_property(TARGET ${_target} APPEND PROPERTY LINK_DEPENDS ${_renditions})
        add_custom_command(TARGET ${_target} POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy ${_renditions} "$<TARGET_BUNDLE_DIR:${_target}>"
            COMMENT "Copying ${_target}'s home-screen icon into its app bundle"
            VERBATIM)
        # The base name of each rendition; iOS reads the scale and the device from the file's name.
        string(CONCAT ICON_KEYS
            "\n  <key>CFBundleIcons</key>"
            "\n  <dict>"
            "\n    <key>CFBundlePrimaryIcon</key>"
            "\n    <dict>"
            "\n      <key>CFBundleIconFiles</key>"
            "\n      <array><string>AppIcon60x60</string></array>"
            "\n    </dict>${_alternate_keys}"
            "\n  </dict>"
            "\n  <key>CFBundleIcons~ipad</key>"
            "\n  <dict>"
            "\n    <key>CFBundlePrimaryIcon</key>"
            "\n    <dict>"
            "\n      <key>CFBundleIconFiles</key>"
            "\n      <array><string>AppIcon60x60</string><string>AppIcon76x76</string>"
            "<string>AppIcon83.5x83.5</string></array>"
            "\n    </dict>${_alternate_keys_ipad}"
            "\n  </dict>")
    endif()
    # The Info.plist, naming the renditions when there are any.
    configure_file("${RETROPP_IOS_TEMPLATE_DIR}/Info.plist.in" "${_root}/Info.plist" @ONLY)
    set_target_properties(${_target} PROPERTIES MACOSX_BUNDLE_INFO_PLIST "${_root}/Info.plist")
    set(_entitlements "")
    if(SDK STREQUAL "iphoneos")
        set(_entitlements "${_root}/Entitlements.plist")
        configure_file("${RETROPP_IOS_TEMPLATE_DIR}/Entitlements.plist.in" "${_entitlements}" @ONLY)
    endif()
    cmake_language(EVAL CODE "cmake_language(DEFER CALL _retropp_ios_sign [[${_target}]] [[${_entitlements}]])")

    if(SDK STREQUAL "iphoneos")
        if(RETROPP_IOS_DEVICE)
            add_custom_target(install-${_target}
                COMMAND "${RETROPP_IOS_XCRUN}" devicectl device install app --device "${RETROPP_IOS_DEVICE}"
                        "$<TARGET_BUNDLE_DIR:${_target}>"
                DEPENDS ${_target}
                COMMENT "Installing ${_target} on ${RETROPP_IOS_DEVICE}"
                VERBATIM)
            add_custom_target(start-${_target}
                COMMAND "${RETROPP_IOS_XCRUN}" devicectl device process launch --device "${RETROPP_IOS_DEVICE}"
                        --console --terminate-existing "${PACKAGE}"
                COMMENT "Starting ${PACKAGE} on ${RETROPP_IOS_DEVICE}"
                USES_TERMINAL
                VERBATIM)
        else()
            foreach(_step install start)
                add_custom_target(${_step}-${_target}
                    COMMAND "${CMAKE_COMMAND}" -E echo
                            "RETROPP_IOS_DEVICE is not set; name the device as `xcrun devicectl list devices` prints it"
                    COMMAND "${CMAKE_COMMAND}" -E false
                    VERBATIM)
            endforeach()
        endif()
    else()
        add_custom_target(install-${_target}
            COMMAND "${RETROPP_IOS_XCRUN}" simctl install booted "$<TARGET_BUNDLE_DIR:${_target}>"
            DEPENDS ${_target}
            COMMENT "Installing ${_target} on the booted Simulator device"
            VERBATIM)
        add_custom_target(start-${_target}
            COMMAND "${RETROPP_IOS_XCRUN}" simctl launch --console-pty booted "${PACKAGE}"
            COMMENT "Starting ${PACKAGE} on the booted Simulator device"
            USES_TERMINAL
            VERBATIM)
    endif()
endfunction()

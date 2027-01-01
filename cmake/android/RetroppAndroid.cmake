# Building an Android program's APK.
#
# Included once by the engine's CMakeLists.txt on an Android configure. On inclusion it finds what the APK
# steps run: the Android SDK (ANDROID_HOME, as a cache variable or else from the environment), its platform
# android.jar, the newest build-tools (aapt2, d8, zipalign, apksigner), platform-tools' adb, a JDK 17 or later
# (javac, jar, keytool), and zip. A missing piece stops the configure, naming it and the sdkmanager package
# that provides it. The build generates one debug keystore that every program's APK is signed with.
#
# retropp_android_apk(<target> PACKAGE <id> LABEL <text>), which retropp_add_program calls for every program
# on Android, turns the program's shared library into build/android/<target>.apk, reading the program's version
# and icons from the target's RETROPP_VERSION, RETROPP_VERSION_CODE, RETROPP_ICON and RETROPP_ALTERNATE_ICONS
# properties:
#   1. the manifest, the activity and the label are written from the templates beside this file; the manifest
#      carries the version, its code as versionCode and the version as versionName, and declares the vibration,
#      network and Wi-Fi multicast permissions. For a program with an icon the manifest names it as the launcher
#      icon, and retropp-iconscale makes the icon's renditions under res/: the launcher icon at the five screen
#      densities, 48 to 192 pixels in mipmap-<density>/, and the adaptive icon's foreground at the same five,
#      108 to 432 pixels in drawable-<density>/, the picture covering the whole layer; the adaptive icon
#      (mipmap-anydpi-v26/icon.xml) and its black background color (values/colors.xml) are written from the
#      templates. A program with named icons (ALTERNATE_ICONS) has each one's renditions beside the primary's,
#      icon_<name>.png, icon_<name>_foreground.png and icon_<name>.xml, over the one background color; its
#      launcher entries are activity aliases, <package>.ProgramIcon for its own icon, enabled, and
#      <package>.ProgramIcon_<name> for each named icon, disabled, all targeting IconActivity, a launch activity
#      written from its template that starts the activity and finishes, and the activity carries no launcher
#      filter of its own;
#   2. aapt2 compiles the res/ directory and links the manifest against android.jar, which writes R.java;
#   3. javac compiles SDL's Java classes, the activity, IconActivity for a program with named icons, and R.java;
#      jar and d8 turn them into classes.dex;
#   4. the stripped library goes to lib/<abi>/, beside classes.dex and the assets/ tree the asset scan fills
#      at each LoadFromPath asset's logical path, and zip adds the three to the linked APK;
#   5. zipalign aligns it and apksigner signs it with the build's debug keystore.
# Beside it, install-<target> runs adb install -r on the APK, and start-<target> starts the program's activity
# on the connected device or emulator. A program's main(argc, argv) receives the string array the launching
# intent carries as "args": adb shell am start -W -n <package>/.MainActivity --esa args <a>,<b>, and what it
# prints to stdout and stderr is in the system log under those tags, with "retropp: main returned <N>" after
# it. cmake/android/RunOnDevice.cmake installs a program, starts it with its arguments and reads its log in
# one step, for a program's test row.

set(RETROPP_ANDROID_COMPILE_SDK 35 CACHE INTERNAL "The Android platform an APK is compiled against")
set(RETROPP_ANDROID_TARGET_SDK  35 CACHE INTERNAL "The Android platform an APK targets")
set(RETROPP_ANDROID_TEMPLATE_DIR "${CMAKE_CURRENT_LIST_DIR}" CACHE INTERNAL "The APK templates")

if(NOT ANDROID_HOME)
    set(ANDROID_HOME "$ENV{ANDROID_HOME}")
endif()
if(NOT ANDROID_HOME)
    message(FATAL_ERROR "The Android build needs the Android SDK: set ANDROID_HOME to the SDK root "
                        "(-DANDROID_HOME=<path> or the environment variable of that name).")
endif()
set(RETROPP_ANDROID_SDK "${ANDROID_HOME}" CACHE INTERNAL "The Android SDK root")

set(RETROPP_ANDROID_JAR "${RETROPP_ANDROID_SDK}/platforms/android-${RETROPP_ANDROID_COMPILE_SDK}/android.jar"
    CACHE INTERNAL "The platform's android.jar")
if(NOT EXISTS "${RETROPP_ANDROID_JAR}")
    message(FATAL_ERROR "The Android build needs ${RETROPP_ANDROID_JAR}: install the SDK package "
                        "\"platforms;android-${RETROPP_ANDROID_COMPILE_SDK}\".")
endif()

file(GLOB _retropp_build_tools LIST_DIRECTORIES true "${RETROPP_ANDROID_SDK}/build-tools/*")
list(SORT _retropp_build_tools COMPARE NATURAL)
list(POP_BACK _retropp_build_tools _retropp_build_tools_dir)
foreach(_tool aapt2 d8 zipalign apksigner)
    string(TOUPPER "${_tool}" _var)
    find_program(RETROPP_ANDROID_${_var} ${_tool} HINTS "${_retropp_build_tools_dir}" NO_DEFAULT_PATH)
    if(NOT RETROPP_ANDROID_${_var})
        message(FATAL_ERROR "The Android build needs ${_tool} from the SDK's build-tools: install the SDK "
                            "package \"build-tools;${RETROPP_ANDROID_COMPILE_SDK}.0.0\".")
    endif()
endforeach()
find_program(RETROPP_ANDROID_ADB adb HINTS "${RETROPP_ANDROID_SDK}/platform-tools" NO_DEFAULT_PATH)
if(NOT RETROPP_ANDROID_ADB)
    message(FATAL_ERROR "The Android build needs adb: install the SDK package \"platform-tools\".")
endif()

find_package(Java 17 COMPONENTS Development REQUIRED)
get_filename_component(_retropp_jdk_bin "${Java_JAVAC_EXECUTABLE}" DIRECTORY)
set(RETROPP_ANDROID_JDK_BIN "${_retropp_jdk_bin}" CACHE INTERNAL "The JDK's bin directory")
find_program(RETROPP_ANDROID_KEYTOOL keytool HINTS "${_retropp_jdk_bin}" NO_DEFAULT_PATH)
if(NOT RETROPP_ANDROID_KEYTOOL)
    message(FATAL_ERROR "The Android build needs keytool beside ${Java_JAVAC_EXECUTABLE}: a JDK 17 or later.")
endif()
find_program(RETROPP_ANDROID_ZIP zip)
if(NOT RETROPP_ANDROID_ZIP)
    message(FATAL_ERROR "The Android build needs zip on the PATH.")
endif()

message(STATUS "Android SDK: ${RETROPP_ANDROID_SDK} (build-tools ${_retropp_build_tools_dir}; "
               "javac ${Java_JAVAC_EXECUTABLE})")

# The debug keystore every program's APK is signed with, generated once per build tree.
set(RETROPP_ANDROID_KEYSTORE "${CMAKE_BINARY_DIR}/android/debug.keystore" CACHE INTERNAL "The debug keystore")
add_custom_command(
    OUTPUT "${RETROPP_ANDROID_KEYSTORE}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_BINARY_DIR}/android"
    COMMAND "${CMAKE_COMMAND}" -E rm -f "${RETROPP_ANDROID_KEYSTORE}"
    COMMAND "${RETROPP_ANDROID_KEYTOOL}" -genkey -keystore "${RETROPP_ANDROID_KEYSTORE}" -storepass android
            -alias androiddebugkey -keypass android -keyalg RSA -keysize 2048 -validity 10000
            -dname "C=US, O=Android, CN=Android Debug"
    COMMENT "Generating the Android debug keystore"
    VERBATIM)
add_custom_target(retropp-android-keystore DEPENDS "${RETROPP_ANDROID_KEYSTORE}")

# Characters a string resource reads specially, escaped so a LABEL is shown as written.
function(_retropp_android_xml_string _out _text)
    string(REPLACE "&" "&amp;" _text "${_text}")
    string(REPLACE "<" "&lt;" _text "${_text}")
    string(REPLACE ">" "&gt;" _text "${_text}")
    string(REPLACE "\\" "\\\\" _text "${_text}")
    string(REPLACE "'" "\\'" _text "${_text}")
    string(REPLACE "\"" "\\\"" _text "${_text}")
    set(${_out} "${_text}" PARENT_SCOPE)
endfunction()

function(retropp_android_apk _target)
    cmake_parse_arguments(PARSE_ARGV 1 _apk "" "PACKAGE;LABEL" "")
    set(PACKAGE    "${_apk_PACKAGE}")
    set(ACTIVITY   "MainActivity")
    set(LIBRARY    "${_target}")
    set(MIN_SDK    "${ANDROID_PLATFORM_LEVEL}")
    set(TARGET_SDK "${RETROPP_ANDROID_TARGET_SDK}")
    _retropp_android_xml_string(LABEL "${_apk_LABEL}")
    get_target_property(VERSION_CODE ${_target} RETROPP_VERSION_CODE)
    get_target_property(VERSION_NAME ${_target} RETROPP_VERSION)
    get_target_property(_icon ${_target} RETROPP_ICON)
    if(_icon)
        set(ICON_ATTRIBUTE "android:icon=\"@mipmap/icon\"")
    else()
        set(ICON_ATTRIBUTE "")
    endif()
    get_target_property(_alternates ${_target} RETROPP_ALTERNATE_ICONS)
    if(NOT _alternates)
        set(_alternates "")
    endif()
    set(_alternate_names "")
    foreach(_entry IN LISTS _alternates)
        string(REGEX REPLACE "=.*$" "" _name "${_entry}")
        list(APPEND _alternate_names "${_name}")
    endforeach()

    # The launcher's entries: the launcher filter on the activity, or, for a program with named icons, an alias per
    # icon with the filter on each, after the launch activity they target.
    string(CONCAT _launcher_filter
        "\n            <intent-filter>"
        "\n                <action android:name=\"android.intent.action.MAIN\" />"
        "\n                <category android:name=\"android.intent.category.LAUNCHER\" />"
        "\n            </intent-filter>")
    if(_alternates)
        set(LAUNCHER_FILTER "")
        string(CONCAT ICON_ACTIVITIES
            "\n        <activity"
            "\n            android:name=\"${_apk_PACKAGE}.IconActivity\""
            "\n            android:exported=\"true\""
            "\n            android:theme=\"@android:style/Theme.NoDisplay\""
            "\n            android:excludeFromRecents=\"true\""
            "\n            android:noHistory=\"true\" />")
        set(_alias_names "ProgramIcon")
        set(_alias_enabled "true")
        set(_alias_mipmaps "icon")
        foreach(_name IN LISTS _alternate_names)
            list(APPEND _alias_names "ProgramIcon_${_name}")
            list(APPEND _alias_enabled "false")
            list(APPEND _alias_mipmaps "icon_${_name}")
        endforeach()
        foreach(_alias _enabled _mipmap IN ZIP_LISTS _alias_names _alias_enabled _alias_mipmaps)
            string(CONCAT ICON_ACTIVITIES "${ICON_ACTIVITIES}"
                "\n        <activity-alias"
                "\n            android:name=\"${_apk_PACKAGE}.${_alias}\""
                "\n            android:targetActivity=\"${_apk_PACKAGE}.IconActivity\""
                "\n            android:exported=\"true\""
                "\n            android:enabled=\"${_enabled}\""
                "\n            android:icon=\"@mipmap/${_mipmap}\""
                "\n            android:label=\"@string/label\">"
                "${_launcher_filter}"
                "\n        </activity-alias>")
        endforeach()
    else()
        set(LAUNCHER_FILTER "${_launcher_filter}")
        set(ICON_ACTIVITIES "")
    endif()

    set(_root "${CMAKE_BINARY_DIR}/android/${_target}")
    set(_src  "${_root}/src")
    set(_res  "${_src}/res")
    set(_work "${_root}/work")
    string(REPLACE "." "/" _package_dir "${PACKAGE}")
    configure_file("${RETROPP_ANDROID_TEMPLATE_DIR}/AndroidManifest.xml.in" "${_src}/AndroidManifest.xml" @ONLY)
    configure_file("${RETROPP_ANDROID_TEMPLATE_DIR}/Activity.java.in"
                   "${_src}/java/${_package_dir}/${ACTIVITY}.java" @ONLY)
    set(_java "${_src}/java/${_package_dir}/${ACTIVITY}.java")
    if(_alternates)
        configure_file("${RETROPP_ANDROID_TEMPLATE_DIR}/IconActivity.java.in"
                       "${_src}/java/${_package_dir}/IconActivity.java" @ONLY)
        list(APPEND _java "${_src}/java/${_package_dir}/IconActivity.java")
    else()
        file(REMOVE "${_src}/java/${_package_dir}/IconActivity.java")
    endif()
    configure_file("${RETROPP_ANDROID_TEMPLATE_DIR}/strings.xml.in" "${_res}/values/strings.xml" @ONLY)
    file(MAKE_DIRECTORY "${_root}/assets")

    file(GLOB _sdl_java CONFIGURE_DEPENDS
        "${RETROPP_ENGINE_SOURCE_DIR}/third_party/sdl/android-project/app/src/main/java/org/libsdl/app/*.java")

    # 1. The icon's resources: each density's launcher icon and adaptive foreground, scaled from the one picture,
    # then the adaptive icon and its background color. A program without an icon has none of them under res/, so a
    # build tree whose program drops its icon removes the ones an earlier configure made.
    set(_densities         mdpi hdpi xhdpi xxhdpi xxxhdpi)
    set(_launcher_sizes    48   72   96    144    192)
    set(_foreground_sizes  108  162  216   324    432)
    set(_resources "${_res}/values/strings.xml")
    set(_icon_resources "")
    foreach(_density IN LISTS _densities)
        list(APPEND _icon_resources "mipmap-${_density}/icon.png" "drawable-${_density}/icon_foreground.png")
    endforeach()
    list(APPEND _icon_resources "mipmap-anydpi-v26/icon.xml" "values/colors.xml")
    if(_icon)
        retropp_iconscale(_scale _scale_dep)
        foreach(_density _launcher _foreground IN ZIP_LISTS _densities _launcher_sizes _foreground_sizes)
            file(MAKE_DIRECTORY "${_res}/mipmap-${_density}" "${_res}/drawable-${_density}")
            add_custom_command(
                OUTPUT "${_res}/mipmap-${_density}/icon.png"
                COMMAND ${_scale} "${_icon}" ${_launcher} "${_res}/mipmap-${_density}/icon.png"
                DEPENDS "${_icon}" ${_scale_dep}
                COMMENT "Scaling ${_target}'s ${_density} launcher icon to ${_launcher} pixels"
                VERBATIM)
            add_custom_command(
                OUTPUT "${_res}/drawable-${_density}/icon_foreground.png"
                COMMAND ${_scale} "${_icon}" ${_foreground} "${_res}/drawable-${_density}/icon_foreground.png"
                DEPENDS "${_icon}" ${_scale_dep}
                COMMENT "Scaling ${_target}'s ${_density} adaptive icon foreground to ${_foreground} pixels"
                VERBATIM)
        endforeach()
        set(FOREGROUND "@drawable/icon_foreground")
        configure_file("${RETROPP_ANDROID_TEMPLATE_DIR}/icon.xml.in" "${_res}/mipmap-anydpi-v26/icon.xml" @ONLY)
        configure_file("${RETROPP_ANDROID_TEMPLATE_DIR}/colors.xml.in" "${_res}/values/colors.xml" COPYONLY)
        foreach(_resource IN LISTS _icon_resources)
            list(APPEND _resources "${_res}/${_resource}")
        endforeach()
    else()
        foreach(_resource IN LISTS _icon_resources)
            file(REMOVE "${_res}/${_resource}")
        endforeach()
    endif()
    # Each named icon's resources, the primary's in shape: its launcher icon and adaptive foreground at each density,
    # then its adaptive icon over the shared background color. A named icon the program does not declare has none of
    # them under res/, so a build tree whose program drops one removes what an earlier configure made for it.
    set(_alternate_resources "")
    foreach(_entry IN LISTS _alternates)
        string(REGEX REPLACE "=.*$" "" _name "${_entry}")
        string(REGEX REPLACE "^[^=]*=" "" _path "${_entry}")
        foreach(_density _launcher _foreground IN ZIP_LISTS _densities _launcher_sizes _foreground_sizes)
            file(MAKE_DIRECTORY "${_res}/mipmap-${_density}" "${_res}/drawable-${_density}")
            add_custom_command(
                OUTPUT "${_res}/mipmap-${_density}/icon_${_name}.png"
                COMMAND ${_scale} "${_path}" ${_launcher} "${_res}/mipmap-${_density}/icon_${_name}.png"
                DEPENDS "${_path}" ${_scale_dep}
                COMMENT "Scaling ${_target}'s ${_density} launcher icon ${_name} to ${_launcher} pixels"
                VERBATIM)
            add_custom_command(
                OUTPUT "${_res}/drawable-${_density}/icon_${_name}_foreground.png"
                COMMAND ${_scale} "${_path}" ${_foreground}
                        "${_res}/drawable-${_density}/icon_${_name}_foreground.png"
                DEPENDS "${_path}" ${_scale_dep}
                COMMENT "Scaling ${_target}'s ${_density} foreground of icon ${_name} to ${_foreground} pixels"
                VERBATIM)
            list(APPEND _alternate_resources "${_res}/mipmap-${_density}/icon_${_name}.png"
                                             "${_res}/drawable-${_density}/icon_${_name}_foreground.png")
        endforeach()
        set(FOREGROUND "@drawable/icon_${_name}_foreground")
        configure_file("${RETROPP_ANDROID_TEMPLATE_DIR}/icon.xml.in" "${_res}/mipmap-anydpi-v26/icon_${_name}.xml"
                       @ONLY)
        list(APPEND _alternate_resources "${_res}/mipmap-anydpi-v26/icon_${_name}.xml")
    endforeach()
    file(GLOB _earlier "${_res}/mipmap-*/icon_*.png" "${_res}/drawable-*/icon_*_foreground.png"
                       "${_res}/mipmap-anydpi-v26/icon_*.xml")
    foreach(_file IN LISTS _earlier)
        if(NOT _file IN_LIST _alternate_resources)
            file(REMOVE "${_file}")
        endif()
    endforeach()
    list(APPEND _resources ${_alternate_resources})
    # The list of resources, rewritten only when it changes, so a resource that leaves the list compiles res/ again.
    string(REPLACE ";" "\n" _resource_list "${_resources}")
    file(CONFIGURE OUTPUT "${_root}/resources.txt" CONTENT "${_resource_list}\n" @ONLY)

    # 2. Resources and the linked manifest; aapt2 writes R.java for the activity's package.
    set(_compiled "${_work}/res.zip")
    set(_linked   "${_work}/linked.apk")
    set(_r_java   "${_work}/gen/${_package_dir}/R.java")
    add_custom_command(
        OUTPUT "${_compiled}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_work}"
        COMMAND "${RETROPP_ANDROID_AAPT2}" compile --dir "${_res}" -o "${_compiled}"
        DEPENDS ${_resources} "${_root}/resources.txt"
        COMMENT "Compiling ${_target}'s Android resources"
        VERBATIM)
    add_custom_command(
        OUTPUT "${_linked}" "${_r_java}"
        COMMAND "${RETROPP_ANDROID_AAPT2}" link -I "${RETROPP_ANDROID_JAR}" --manifest "${_src}/AndroidManifest.xml"
                --java "${_work}/gen" -o "${_linked}" "${_compiled}"
        DEPENDS "${_compiled}" "${_src}/AndroidManifest.xml"
        COMMENT "Linking ${_target}'s Android manifest"
        VERBATIM)

    # 3. The Java classes: SDL's, the activity (with IconActivity for a program with named icons) and R.java,
    # compiled, archived and converted to classes.dex.
    set(_jar "${_work}/app.jar")
    set(_dex "${_work}/dex/classes.dex")
    add_custom_command(
        OUTPUT "${_jar}"
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${_work}/classes"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_work}/classes"
        COMMAND "${Java_JAVAC_EXECUTABLE}" --release 17 -encoding UTF-8 -cp "${RETROPP_ANDROID_JAR}"
                -d "${_work}/classes" ${_sdl_java} ${_java} "${_r_java}"
        COMMAND "${Java_JAR_EXECUTABLE}" cf "${_jar}" -C "${_work}/classes" .
        DEPENDS ${_sdl_java} ${_java} "${_r_java}"
        COMMENT "Compiling ${_target}'s Java classes"
        VERBATIM)
    add_custom_command(
        OUTPUT "${_dex}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_work}/dex"
        COMMAND "${RETROPP_ANDROID_D8}" "${_jar}" --lib "${RETROPP_ANDROID_JAR}" --output "${_work}/dex"
        DEPENDS "${_jar}"
        COMMENT "Converting ${_target}'s Java classes to classes.dex"
        VERBATIM)

    # 4–5. The library, classes.dex and the assets tree into the APK; aligned, then signed.
    set(_unaligned "${_work}/unaligned.apk")
    set(_aligned   "${_work}/aligned.apk")
    set(_apk       "${CMAKE_BINARY_DIR}/android/${_target}.apk")
    add_custom_command(
        OUTPUT "${_apk}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_root}/lib/${ANDROID_ABI}" "${_root}/assets"
        COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_FILE:${_target}>" "${_root}/lib/${ANDROID_ABI}/"
        COMMAND "${CMAKE_COMMAND}" -E copy "${_dex}" "${_root}/classes.dex"
        COMMAND "${CMAKE_COMMAND}" -E copy "${_linked}" "${_unaligned}"
        COMMAND "${CMAKE_COMMAND}" -E chdir "${_root}"
                "${RETROPP_ANDROID_ZIP}" -q -r -D -u "${_unaligned}" classes.dex lib assets
        COMMAND "${RETROPP_ANDROID_ZIPALIGN}" -f 4 "${_unaligned}" "${_aligned}"
        # apksigner is a Java program its launcher starts with the first java on PATH: the JDK found above
        # goes first, and native access is granted to the signing provider it loads, which a JDK 22 or
        # later otherwise warns about on every run.
        COMMAND "${CMAKE_COMMAND}" -E env --modify "PATH=path_list_prepend:${RETROPP_ANDROID_JDK_BIN}"
                "${RETROPP_ANDROID_APKSIGNER}" -J-enable-native-access=ALL-UNNAMED sign
                --ks "${RETROPP_ANDROID_KEYSTORE}" --ks-pass pass:android --out "${_apk}" "${_aligned}"
        DEPENDS ${_target} "$<TARGET_FILE:${_target}>" "${_dex}" "${_linked}" "${RETROPP_ANDROID_KEYSTORE}"
                retropp-android-keystore
        COMMENT "Packaging ${_apk}"
        VERBATIM)
    add_custom_target(${_target}-apk ALL DEPENDS "${_apk}")
    add_custom_target(install-${_target}
        COMMAND "${RETROPP_ANDROID_ADB}" install -r "${_apk}"
        DEPENDS ${_target}-apk
        COMMENT "Installing ${_apk}"
        VERBATIM)
    add_custom_target(start-${_target}
        COMMAND "${RETROPP_ANDROID_ADB}" shell am start -W -n "${PACKAGE}/.${ACTIVITY}"
        COMMENT "Starting ${PACKAGE}/.${ACTIVITY}"
        VERBATIM)
endfunction()

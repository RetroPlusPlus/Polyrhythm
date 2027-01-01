#include "src/android_icon.h"

#if defined(__ANDROID__)

#include <SDL3/SDL_log.h>
#include <SDL3/SDL_system.h>  // SDL_GetAndroidActivity
#include <jni.h>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "src/android_jni.h"

namespace retropp::detail {
namespace {

// The package manager's values (android.jar, API 35).
constexpr jint kGetActivities          = 1;    // PackageManager.GET_ACTIVITIES
constexpr jint kMatchDisabledComponents = 512;  // PackageManager.MATCH_DISABLED_COMPONENTS, API 24
constexpr jint kStateDefault           = 0;    // PackageManager.COMPONENT_ENABLED_STATE_DEFAULT
constexpr jint kStateEnabled           = 1;    // PackageManager.COMPONENT_ENABLED_STATE_ENABLED
constexpr jint kStateDisabled          = 2;    // PackageManager.COMPONENT_ENABLED_STATE_DISABLED
constexpr jint kDontKillApp            = 1;    // PackageManager.DONT_KILL_APP

// The aliases' names after "<package>.": the program's own icon's, and the prefix of a named icon's.
constexpr std::string_view kOwnAlias   = "ProgramIcon";
constexpr std::string_view kNamedAlias = "ProgramIcon_";

// The characters of a Java string; empty for null.
std::string text(JNIEnv* env, jstring value) noexcept {
    if (value == nullptr) return {};
    const char* const chars = env->GetStringUTFChars(value, nullptr);
    if (jni::takeException(env) != nullptr || chars == nullptr) return {};
    std::string copied{chars};
    env->ReleaseStringUTFChars(value, chars);
    return copied;
}

// The text of an exception, Throwable.toString: its class and its message.
std::string describe(JNIEnv* env, jthrowable thrown) noexcept {
    jni::LocalFrame frame(env);
    const jclass    throwable = env->FindClass("java/lang/Throwable");
    if (jni::takeException(env) != nullptr || throwable == nullptr) return "an exception";
    const jmethodID toString = env->GetMethodID(throwable, "toString", "()Ljava/lang/String;");
    if (jni::takeException(env) != nullptr || toString == nullptr) return "an exception";
    const auto said = static_cast<jstring>(env->CallObjectMethod(thrown, toString));
    if (jni::takeException(env) != nullptr) return "an exception";
    return text(env, said);
}

// The lookups and calls of one conversation with Java, stopping at the first that fails: the VM permits no further
// call while an exception is pending, so it is taken, kept as the reason and cleared, and every later lookup answers
// nothing. Every reference one makes belongs to the caller's frame.
class Calls {
public:
    explicit Calls(JNIEnv* env) noexcept : env_(env) {}

    [[nodiscard]] JNIEnv* env() const noexcept { return env_; }
    [[nodiscard]] bool failed() const noexcept { return !reason_.empty(); }
    [[nodiscard]] const std::string& reason() const noexcept { return reason_; }

    // Whether the last call into Java threw; the first exception is kept as the reason, prefixed by `what`.
    bool threw(std::string_view what) noexcept {
        const jthrowable thrown = jni::takeException(env_);
        if (thrown == nullptr) return false;
        if (reason_.empty()) reason_ = std::string{what} + ": " + describe(env_, thrown);
        return true;
    }

    // Keeps `why` as the reason when there is none yet.
    void fail(std::string why) noexcept {
        if (reason_.empty()) reason_ = std::move(why);
    }

    jclass type(const char* name) noexcept {
        if (failed()) return nullptr;
        const jclass found = env_->FindClass(name);
        if (threw(name) || found == nullptr) return none<jclass>(name);
        return found;
    }

    jmethodID method(jclass owner, const char* name, const char* signature) noexcept {
        if (failed()) return nullptr;
        const jmethodID found = env_->GetMethodID(owner, name, signature);
        if (threw(name) || found == nullptr) return none<jmethodID>(name);
        return found;
    }

    jmethodID staticMethod(jclass owner, const char* name, const char* signature) noexcept {
        if (failed()) return nullptr;
        const jmethodID found = env_->GetStaticMethodID(owner, name, signature);
        if (threw(name) || found == nullptr) return none<jmethodID>(name);
        return found;
    }

    jfieldID field(jclass owner, const char* name, const char* signature) noexcept {
        if (failed()) return nullptr;
        const jfieldID found = env_->GetFieldID(owner, name, signature);
        if (threw(name) || found == nullptr) return none<jfieldID>(name);
        return found;
    }

private:
    template <class T>
    T none(const char* name) noexcept {
        fail(std::string{name} + " is missing");
        return nullptr;
    }

    JNIEnv*     env_ = nullptr;
    std::string reason_;
};

// The program's activity, its package manager and its package's name.
struct Package {
    jobject     activity = nullptr;
    jobject     manager  = nullptr;
    jclass      managerType = nullptr;  // android.content.pm.PackageManager
    jstring     javaName = nullptr;
    std::string name;
};

Package package(Calls& calls) noexcept {
    JNIEnv* const env = calls.env();
    Package       found;
    found.activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (found.activity == nullptr) {
        calls.fail("the program has no activity");
        return found;
    }
    const jclass    activity          = env->GetObjectClass(found.activity);
    const jmethodID getPackageManager = calls.method(activity, "getPackageManager",
                                                     "()Landroid/content/pm/PackageManager;");
    const jmethodID getPackageName    = calls.method(activity, "getPackageName", "()Ljava/lang/String;");
    found.managerType                 = calls.type("android/content/pm/PackageManager");
    if (calls.failed()) return found;
    found.manager = env->CallObjectMethod(found.activity, getPackageManager);
    if (calls.threw("getPackageManager")) return found;
    found.javaName = static_cast<jstring>(env->CallObjectMethod(found.activity, getPackageName));
    if (calls.threw("getPackageName")) return found;
    found.name = text(env, found.javaName);
    return found;
}

// A ComponentName for the class `className` of the package.
jobject component(Calls& calls, const Package& in, const std::string& className) noexcept {
    JNIEnv* const   env  = calls.env();
    const jclass    type = calls.type("android/content/ComponentName");
    const jmethodID make = calls.method(type, "<init>", "(Ljava/lang/String;Ljava/lang/String;)V");
    if (calls.failed()) return nullptr;
    const jstring javaClass = jni::toJava(env, className);
    if (javaClass == nullptr) {
        calls.fail("the alias's name could not be made");
        return nullptr;
    }
    const jobject made = env->NewObject(type, make, in.javaName, javaClass);
    if (calls.threw("ComponentName")) return nullptr;
    return made;
}

// The class name of the alias of the icon named `icon`, the empty name the program's own.
std::string aliasOf(const Package& in, const std::string& icon) {
    return in.name + "." + std::string{icon.empty() ? kOwnAlias : kNamedAlias} + icon;
}

// One of the program's icon aliases: the icon's name, empty for the program's own, and whether it is enabled.
struct Alias {
    std::string icon;
    bool        enabled = false;
};

// Every icon alias of the package, in the manifest's order, a disabled one included: each activity entry with a
// target whose name is <package>.ProgramIcon or begins <package>.ProgramIcon_. An alias is enabled when its setting
// says so or, with the setting at its default, when the manifest does.
std::vector<Alias> aliases(Calls& calls, const Package& in) noexcept {
    JNIEnv* const      env = calls.env();
    std::vector<Alias> found;
    const jmethodID getPackageInfo = calls.method(in.managerType, "getPackageInfo",
                                                  "(Ljava/lang/String;I)Landroid/content/pm/PackageInfo;");
    const jmethodID getComponentEnabledSetting =
        calls.method(in.managerType, "getComponentEnabledSetting", "(Landroid/content/ComponentName;)I");
    const jclass   packageInfo    = calls.type("android/content/pm/PackageInfo");
    const jfieldID activities     = calls.field(packageInfo, "activities", "[Landroid/content/pm/ActivityInfo;");
    const jclass   activityInfo   = calls.type("android/content/pm/ActivityInfo");
    const jfieldID name           = calls.field(activityInfo, "name", "Ljava/lang/String;");
    const jfieldID targetActivity = calls.field(activityInfo, "targetActivity", "Ljava/lang/String;");
    const jfieldID enabled        = calls.field(activityInfo, "enabled", "Z");
    if (calls.failed()) return found;

    const jobject info =
        env->CallObjectMethod(in.manager, getPackageInfo, in.javaName, kGetActivities | kMatchDisabledComponents);
    if (calls.threw("getPackageInfo") || info == nullptr) return found;
    const auto entries = static_cast<jobjectArray>(env->GetObjectField(info, activities));
    if (calls.threw("PackageInfo.activities") || entries == nullptr) return found;

    const std::string own   = aliasOf(in, "");
    const std::string named = in.name + "." + std::string{kNamedAlias};
    const jsize       count = env->GetArrayLength(entries);
    for (jsize i = 0; i < count; ++i) {
        jni::LocalFrame frame(env);
        const jobject   entry = env->GetObjectArrayElement(entries, i);
        if (calls.threw("PackageInfo.activities") || entry == nullptr) return {};
        if (env->GetObjectField(entry, targetActivity) == nullptr) continue;  // an activity, not an alias
        const std::string className = text(env, static_cast<jstring>(env->GetObjectField(entry, name)));
        Alias             alias;
        if (className == own) {
            alias.icon = "";
        } else if (className.starts_with(named)) {
            alias.icon = className.substr(named.size());
        } else {
            continue;
        }
        const jobject componentName = component(calls, in, className);
        if (calls.failed()) return {};
        const jint state = env->CallIntMethod(in.manager, getComponentEnabledSetting, componentName);
        if (calls.threw("getComponentEnabledSetting")) return {};
        alias.enabled = state == kStateEnabled || (state == kStateDefault && env->GetBooleanField(entry, enabled));
        found.push_back(std::move(alias));
    }
    return found;
}

// Sets the alias of the icon named `icon` to `state`, without stopping the program.
bool setAlias(Calls& calls, const Package& in, const std::string& icon, jint state) noexcept {
    JNIEnv* const   env = calls.env();
    const jmethodID setComponentEnabledSetting =
        calls.method(in.managerType, "setComponentEnabledSetting", "(Landroid/content/ComponentName;II)V");
    const jobject componentName = component(calls, in, aliasOf(in, icon));
    if (calls.failed()) return false;
    env->CallVoidMethod(in.manager, setComponentEnabledSetting, componentName, state, kDontKillApp);
    return !calls.threw("setComponentEnabledSetting");
}

// The named icon's launcher icon drawn into a bitmap at its own size, for the card's icon: the recent apps read a
// task's icon from a bitmap, and an adaptive icon is a drawable, not a bitmap, so it is drawn.
jobject drawnIcon(Calls& calls, jobject resources, jint id) noexcept {
    JNIEnv* const   env           = calls.env();
    const jclass    resourcesType = calls.type("android/content/res/Resources");
    const jmethodID getDrawable  = calls.method(
        resourcesType, "getDrawable", "(ILandroid/content/res/Resources$Theme;)Landroid/graphics/drawable/Drawable;");
    const jclass    drawableType = calls.type("android/graphics/drawable/Drawable");
    const jmethodID width        = calls.method(drawableType, "getIntrinsicWidth", "()I");
    const jmethodID height       = calls.method(drawableType, "getIntrinsicHeight", "()I");
    const jmethodID setBounds    = calls.method(drawableType, "setBounds", "(IIII)V");
    const jmethodID draw         = calls.method(drawableType, "draw", "(Landroid/graphics/Canvas;)V");
    const jclass    bitmapType   = calls.type("android/graphics/Bitmap");
    const jmethodID createBitmap = calls.staticMethod(bitmapType, "createBitmap",
                                                      "(IILandroid/graphics/Bitmap$Config;)Landroid/graphics/Bitmap;");
    const jclass    configType   = calls.type("android/graphics/Bitmap$Config");
    const jclass    canvasType   = calls.type("android/graphics/Canvas");
    const jmethodID makeCanvas   = calls.method(canvasType, "<init>", "(Landroid/graphics/Bitmap;)V");
    if (calls.failed()) return nullptr;
    const jfieldID argb = env->GetStaticFieldID(configType, "ARGB_8888", "Landroid/graphics/Bitmap$Config;");
    if (calls.threw("ARGB_8888") || argb == nullptr) return nullptr;
    const jobject config = env->GetStaticObjectField(configType, argb);
    if (calls.threw("ARGB_8888")) return nullptr;

    const jobject drawable = env->CallObjectMethod(resources, getDrawable, id, nullptr);
    if (calls.threw("getDrawable") || drawable == nullptr) return nullptr;
    const jint w = env->CallIntMethod(drawable, width);
    const jint h = env->CallIntMethod(drawable, height);
    if (calls.threw("getIntrinsicWidth") || w <= 0 || h <= 0) return nullptr;
    const jobject bitmap = env->CallStaticObjectMethod(bitmapType, createBitmap, w, h, config);
    if (calls.threw("createBitmap") || bitmap == nullptr) return nullptr;
    const jobject canvas = env->NewObject(canvasType, makeCanvas, bitmap);
    if (calls.threw("Canvas")) return nullptr;
    env->CallVoidMethod(drawable, setBounds, 0, 0, w, h);
    env->CallVoidMethod(drawable, draw, canvas);
    if (calls.threw("Drawable.draw")) return nullptr;
    return bitmap;
}

// Sets the task's card to the named icon's launcher icon, mipmap/icon_<name>, drawn (drawnIcon), with the launcher
// icon's background, color/icon_background, as the description's primary color — the ground the recent apps draw a
// task's icon on — or, for the empty name, to the description's defaults, which show the program's own.
bool setTaskIcon(Calls& calls, const Package& in, const std::string& icon) noexcept {
    JNIEnv* const   env               = calls.env();
    const jclass    activity          = env->GetObjectClass(in.activity);
    const jmethodID setTaskDescription = calls.method(activity, "setTaskDescription",
                                                      "(Landroid/app/ActivityManager$TaskDescription;)V");
    const jclass    descriptionType   = calls.type("android/app/ActivityManager$TaskDescription");
    if (calls.failed()) return false;

    jobject description = nullptr;
    if (icon.empty()) {
        const jmethodID make = calls.method(descriptionType, "<init>", "()V");
        if (calls.failed()) return false;
        description = env->NewObject(descriptionType, make);
    } else {
        const jmethodID getResources  = calls.method(activity, "getResources", "()Landroid/content/res/Resources;");
        const jclass    resourcesType = calls.type("android/content/res/Resources");
        const jmethodID getIdentifier = calls.method(resourcesType, "getIdentifier",
                                                     "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)I");
        const jmethodID getColor      = calls.method(resourcesType, "getColor",
                                                     "(ILandroid/content/res/Resources$Theme;)I");
        if (calls.failed()) return false;
        const jobject resources = env->CallObjectMethod(in.activity, getResources);
        if (calls.threw("getResources") || resources == nullptr) return false;
        const jstring resourceName   = jni::toJava(env, "icon_" + icon);
        const jstring mipmap         = jni::toJava(env, "mipmap");
        const jstring backgroundName = jni::toJava(env, "icon_background");
        const jstring color          = jni::toJava(env, "color");
        if (resourceName == nullptr || mipmap == nullptr || backgroundName == nullptr || color == nullptr) {
            calls.fail("the icon's resource name could not be made");
            return false;
        }
        const jint id = env->CallIntMethod(resources, getIdentifier, resourceName, mipmap, in.javaName);
        if (calls.threw("getIdentifier")) return false;
        if (id == 0) {
            calls.fail("the package has no launcher icon mipmap/icon_" + icon);
            return false;
        }
        const jint backgroundId = env->CallIntMethod(resources, getIdentifier, backgroundName, color, in.javaName);
        if (calls.threw("getIdentifier")) return false;
        if (backgroundId == 0) {
            calls.fail("the package has no launcher icon background color/icon_background");
            return false;
        }
        const jint background = env->CallIntMethod(resources, getColor, backgroundId, nullptr);
        if (calls.threw("getColor")) return false;
        const jobject bitmap = drawnIcon(calls, resources, id);
        if (calls.failed()) return false;
        const jmethodID make =
            calls.method(descriptionType, "<init>", "(Ljava/lang/String;Landroid/graphics/Bitmap;I)V");
        if (calls.failed()) return false;
        description = env->NewObject(descriptionType, make, nullptr, bitmap, background);
    }
    if (calls.threw("TaskDescription") || description == nullptr) return false;
    env->CallVoidMethod(in.activity, setTaskDescription, description);
    return !calls.threw("setTaskDescription");
}

std::vector<std::string> readNames() noexcept {
    JNIEnv* const env = jni::environment();
    if (env == nullptr) return {};
    jni::LocalFrame frame(env);
    Calls           calls(env);
    const Package   in = package(calls);
    std::vector<std::string> names;
    if (!calls.failed()) {
        for (const Alias& alias : aliases(calls, in)) {
            if (!alias.icon.empty()) names.push_back(alias.icon);
        }
    }
    if (calls.failed()) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "The program's named icons could not be read: %s",
                    calls.reason().c_str());
        return {};
    }
    return names;
}

}  // namespace

const std::vector<std::string>& androidIconNames() noexcept {
    static const std::vector<std::string> names = readNames();
    return names;
}

std::string androidShownIcon() noexcept {
    if (androidIconNames().empty()) return {};
    JNIEnv* const env = jni::environment();
    if (env == nullptr) return {};
    jni::LocalFrame frame(env);
    Calls           calls(env);
    const Package   in = package(calls);
    std::string     shown;
    if (!calls.failed()) {
        for (const Alias& alias : aliases(calls, in)) {
            if (alias.enabled && !alias.icon.empty()) {
                shown = alias.icon;
                break;
            }
        }
    }
    if (calls.failed()) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "The program's named icons could not be read: %s",
                    calls.reason().c_str());
        return {};
    }
    return shown;
}

bool androidIcon(const std::string& name, const std::string& shown) noexcept {
    JNIEnv* const env = jni::environment();
    if (env == nullptr) return false;
    jni::LocalFrame frame(env);
    Calls           calls(env);
    const Package   in = package(calls);
    // The new alias first, so the launcher never sees the program without an entry; then the one shown.
    bool switched = !calls.failed() && setAlias(calls, in, name, kStateEnabled);
    if (switched && shown != name && !setAlias(calls, in, shown, kStateDisabled)) {
        Calls undo(env);  // two entries on the launcher are put back to the one shown
        static_cast<void>(setAlias(undo, in, name, kStateDisabled));
        switched = false;
    }
    if (!switched) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "The window's icon was refused: %s", calls.reason().c_str());
        return false;
    }
    androidTaskIcon(name);
    return true;
}

void androidTaskIcon(const std::string& name) noexcept {
    JNIEnv* const env = jni::environment();
    if (env == nullptr) return;
    jni::LocalFrame frame(env);
    Calls           calls(env);
    const Package   in = package(calls);
    if (calls.failed() || !setTaskIcon(calls, in, name)) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "The task's icon among the recent apps was refused: %s",
                    calls.reason().c_str());
    }
}

}  // namespace retropp::detail

#endif  // __ANDROID__

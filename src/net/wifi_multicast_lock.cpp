// The Wi-Fi multicast lock, held for as long as any datagram socket is bound.
//
// One lock serves the process: WifiManager.MulticastLock, reference-counted, created from the application's
// context the first time a datagram socket is bound. The system releases it when the process ends, so a program
// that exits or crashes never leaves the radio's filter lifted.
//
// The count kept here is the number of acquisitions the system accepted. A release is passed on only while that
// count is above zero: the lock throws when released more often than it was acquired, and a count that went
// below zero would leave the next acquisition unheard.

#include "src/net/wifi_multicast_lock.h"

#if defined(__ANDROID__)

#include "src/net/android_jni.h"

#include <cstddef>
#include <mutex>

namespace retropp::net::detail {
namespace {

std::mutex  guard;
jobject     lock      = nullptr;  // the MulticastLock, a global reference, once made
jmethodID   acquire   = nullptr;
jmethodID   release   = nullptr;
jmethodID   isHeld    = nullptr;
bool        attempted = false;    // the lock is made once; a device that refused it is not asked again
std::size_t accepted  = 0;        // acquisitions the system accepted and no release has yet answered

// Makes the lock from the application's context: getSystemService(Context.WIFI_SERVICE), then
// createMulticastLock with a tag naming what holds it. Called with the guard held.
void make(JNIEnv* env) {
    attempted = true;
    jni::LocalFrame frame(env);

    const auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (jni::takeException(env) != nullptr || activity == nullptr) return;
    const jclass activityClass = env->GetObjectClass(activity);
    const jmethodID getApplicationContext =
        env->GetMethodID(activityClass, "getApplicationContext", "()Landroid/content/Context;");
    if (jni::takeException(env) != nullptr || getApplicationContext == nullptr) return;
    const jobject application = env->CallObjectMethod(activity, getApplicationContext);
    if (jni::takeException(env) != nullptr || application == nullptr) return;

    const jclass context = env->FindClass("android/content/Context");
    if (jni::takeException(env) != nullptr || context == nullptr) return;
    const jfieldID wifiService = env->GetStaticFieldID(context, "WIFI_SERVICE", "Ljava/lang/String;");
    if (jni::takeException(env) != nullptr || wifiService == nullptr) return;
    const jobject name = env->GetStaticObjectField(context, wifiService);
    if (jni::takeException(env) != nullptr || name == nullptr) return;
    const jmethodID getSystemService =
        env->GetMethodID(context, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;");
    if (jni::takeException(env) != nullptr || getSystemService == nullptr) return;
    const jobject manager = env->CallObjectMethod(application, getSystemService, name);
    if (jni::takeException(env) != nullptr || manager == nullptr) return;

    const jclass wifiManager = env->FindClass("android/net/wifi/WifiManager");
    if (jni::takeException(env) != nullptr || wifiManager == nullptr) return;
    const jmethodID createMulticastLock = env->GetMethodID(
        wifiManager, "createMulticastLock", "(Ljava/lang/String;)Landroid/net/wifi/WifiManager$MulticastLock;");
    if (jni::takeException(env) != nullptr || createMulticastLock == nullptr) return;
    const jstring tag = jni::toJava(env, "retropp datagram");
    if (tag == nullptr) return;
    const jobject made = env->CallObjectMethod(manager, createMulticastLock, tag);
    if (jni::takeException(env) != nullptr || made == nullptr) return;

    const jclass multicastLock = env->FindClass("android/net/wifi/WifiManager$MulticastLock");
    if (jni::takeException(env) != nullptr || multicastLock == nullptr) return;
    const jmethodID setReferenceCounted = env->GetMethodID(multicastLock, "setReferenceCounted", "(Z)V");
    acquire = env->GetMethodID(multicastLock, "acquire", "()V");
    release = env->GetMethodID(multicastLock, "release", "()V");
    isHeld  = env->GetMethodID(multicastLock, "isHeld", "()Z");
    if (jni::takeException(env) != nullptr || setReferenceCounted == nullptr || acquire == nullptr ||
        release == nullptr || isHeld == nullptr) {
        return;
    }
    env->CallVoidMethod(made, setReferenceCounted, JNI_TRUE);
    if (jni::takeException(env) != nullptr) return;

    lock = env->NewGlobalRef(made);
}

}  // namespace

void acquireWifiMulticast() noexcept {
    JNIEnv* const env = jni::environment();
    if (env == nullptr) return;

    const std::lock_guard<std::mutex> held(guard);
    if (!attempted) make(env);
    if (lock == nullptr) return;

    env->CallVoidMethod(lock, acquire);
    if (jni::takeException(env) != nullptr) return;
    ++accepted;
}

void releaseWifiMulticast() noexcept {
    JNIEnv* const env = jni::environment();
    if (env == nullptr) return;

    const std::lock_guard<std::mutex> held(guard);
    if (lock == nullptr || accepted == 0) return;

    --accepted;
    env->CallVoidMethod(lock, release);
    static_cast<void>(jni::takeException(env));
}

bool wifiMulticastHeld() noexcept {
    JNIEnv* const env = jni::environment();
    if (env == nullptr) return false;

    const std::lock_guard<std::mutex> held(guard);
    if (lock == nullptr) return false;

    const jboolean answer = env->CallBooleanMethod(lock, isHeld);
    if (jni::takeException(env) != nullptr) return false;
    return answer == JNI_TRUE;
}

}  // namespace retropp::net::detail

#endif  // __ANDROID__

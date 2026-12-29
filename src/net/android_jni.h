#pragma once

// The JNI the Android networking files share: the calling thread's environment, a frame that frees every local
// reference made inside it, the read of an exception a Java call left pending, and the conversions between the
// engine's bytes and Java's. Included by the Android-only files of the transport alone.

#if defined(__ANDROID__)

#include <SDL3/SDL_system.h>  // SDL_GetAndroidJNIEnv
#include <jni.h>

#include <cstddef>
#include <initializer_list>
#include <span>
#include <string>
#include <vector>

namespace retropp::net::jni {

// The environment of the calling thread, or null when there is none. SDL attaches a thread to the VM the first
// time it asks and detaches it when the thread ends, so a thread the engine starts has one as well as SDL's own.
// An environment belongs to its thread and is never handed to another.
[[nodiscard]] inline JNIEnv* environment() noexcept { return static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv()); }

// Frees every local reference made while it is alive. A native thread attached to the VM frees none on its own
// until it detaches, and the VM guarantees room for only sixteen, so each call that touches Java runs inside one.
class LocalFrame {
public:
    explicit LocalFrame(JNIEnv* env, jint capacity = 64) noexcept : env_(env) {
        if (env_ == nullptr) return;
        pushed_ = env_->PushLocalFrame(capacity) == 0;
        if (!pushed_) env_->ExceptionClear();  // the VM reports a frame it could not make as OutOfMemoryError
    }
    ~LocalFrame() {
        if (pushed_) env_->PopLocalFrame(nullptr);
    }

    LocalFrame(const LocalFrame&)            = delete;
    LocalFrame& operator=(const LocalFrame&) = delete;

    [[nodiscard]] bool pushed() const noexcept { return pushed_; }

private:
    JNIEnv* env_    = nullptr;
    bool    pushed_ = false;
};

// Takes the exception the last call left pending and clears it, so none leaves the transport. Null when the call
// threw nothing. Every call into Java is followed by this before the next one: the VM permits no other call while
// an exception is pending.
[[nodiscard]] inline jthrowable takeException(JNIEnv* env) noexcept {
    if (!env->ExceptionCheck()) return nullptr;
    const jthrowable thrown = env->ExceptionOccurred();
    env->ExceptionClear();
    return thrown;
}

// Whether `thrown`, or any exception in its chain of causes, is an instance of one of `kinds`. The chain is read
// through Throwable.getCause, which answers null at its end; a chain longer than any a library builds is cut off.
[[nodiscard]] inline bool causedBy(JNIEnv* env, jthrowable thrown, std::initializer_list<jclass> kinds) noexcept {
    LocalFrame   frame(env);
    const jclass throwable = env->FindClass("java/lang/Throwable");
    if (takeException(env) != nullptr || throwable == nullptr) return false;
    const jmethodID getCause = env->GetMethodID(throwable, "getCause", "()Ljava/lang/Throwable;");
    if (takeException(env) != nullptr || getCause == nullptr) return false;

    constexpr int kLongestChain = 16;
    jthrowable    link          = thrown;
    for (int depth = 0; link != nullptr && depth < kLongestChain; ++depth) {
        for (const jclass kind : kinds) {
            if (kind != nullptr && env->IsInstanceOf(link, kind)) return true;
        }
        link = static_cast<jthrowable>(env->CallObjectMethod(link, getCause));
        if (takeException(env) != nullptr) return false;
    }
    return false;
}

// A Java string holding `text`. Null, with the exception cleared, when the VM cannot make one.
[[nodiscard]] inline jstring toJava(JNIEnv* env, const std::string& text) noexcept {
    const jstring made = env->NewStringUTF(text.c_str());
    if (takeException(env) != nullptr) return nullptr;
    return made;
}

// A Java byte array holding a copy of `bytes`.
[[nodiscard]] inline jbyteArray toJava(JNIEnv* env, std::span<const std::byte> bytes) noexcept {
    const jbyteArray made = env->NewByteArray(static_cast<jsize>(bytes.size()));
    if (takeException(env) != nullptr || made == nullptr) return nullptr;
    env->SetByteArrayRegion(made, 0, static_cast<jsize>(bytes.size()), reinterpret_cast<const jbyte*>(bytes.data()));
    if (takeException(env) != nullptr) return nullptr;
    return made;
}

// The bytes of a Java byte array, copied out.
[[nodiscard]] inline std::vector<std::byte> fromJava(JNIEnv* env, jbyteArray array) noexcept {
    if (array == nullptr) return {};
    const jsize            length = env->GetArrayLength(array);
    std::vector<std::byte> bytes(static_cast<std::size_t>(length));
    env->GetByteArrayRegion(array, 0, length, reinterpret_cast<jbyte*>(bytes.data()));
    if (takeException(env) != nullptr) return {};
    return bytes;
}

// A direct ByteBuffer over `bytes`, which Java reads and writes in place. It holds no copy, so it is made for one
// call and dropped before the memory under it moves. An empty span gets a buffer of no capacity over a byte that
// is never touched, since the VM is not promised to accept a null address.
[[nodiscard]] inline jobject directBuffer(JNIEnv* env, std::span<std::byte> bytes) noexcept {
    static std::byte nothing{};
    std::byte* const first = bytes.empty() ? &nothing : bytes.data();
    const jobject    made  = env->NewDirectByteBuffer(first, static_cast<jlong>(bytes.size()));
    if (takeException(env) != nullptr) return nullptr;
    return made;
}

}  // namespace retropp::net::jni

#endif  // __ANDROID__

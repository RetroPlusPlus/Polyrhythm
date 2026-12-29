// TLS on Android: the device's own provider, reached as javax.net.ssl.SSLEngine through JNI.
//
// SSLEngine moves bytes between buffers it is handed and never touches a socket, so it layers over whatever
// carrier this file holds — a socket or the in-process pair. Three buffers sit between the carrier and the
// provider: ciphertext taken off the carrier and not yet consumed, ciphertext the provider produced and the
// carrier has not yet taken, and plaintext decrypted and not yet asked for. A byte is reported sent only once its
// ciphertext has left this process, so a caller that retries with its remainder never has a byte encrypted twice.
//
// Every class this file calls is the platform's own and is reached from C++ alone. A program carries no Java for
// TLS, so one that never names TLS carries none of it, and the system class loader finds each class from any
// thread — a link's own thread included, where a class shipped inside the program would not be found.
//
// A client always validates what its peer presents. With nothing pinned, the device's system trust store decides
// and the provider checks the certificate against the host name during the handshake. With certificates pinned,
// they are the provider's only trust material, so a certificate no public authority signed can complete a
// handshake at all, and once it has, the peer's own certificate is compared byte for byte with the pins. No path
// accepts a certificate this file did not judge.
//
// A server's identity is read into this process's memory and nowhere else; nothing is written to the device's key
// store.
//
// Each call runs inside its own JNI frames and clears any exception it caused before it returns, so the thread it
// ran on keeps no reference and no pending exception afterward.

#include "src/net/tls.h"

#if defined(__ANDROID__)

#include "src/net/android_jni.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <utility>

namespace retropp::net {
namespace {

// One hop between the carrier and this file's buffers. A TLS record tops out just above 16 KiB, so a whole record
// usually crosses in one pass.
constexpr std::size_t kHop = 16384;

// The classes, methods and constants this file calls, looked up once per process and kept as global references.
struct Java {
    jclass    sslContext = nullptr;
    jmethodID sslContextGetDefault = nullptr;
    jmethodID sslContextGetInstance = nullptr;
    jmethodID sslContextInit = nullptr;
    jmethodID sslContextCreateEngine = nullptr;
    jmethodID sslContextCreateServerEngine = nullptr;

    jclass    sslEngine = nullptr;
    jmethodID engineSetUseClientMode = nullptr;
    jmethodID engineGetParameters = nullptr;
    jmethodID engineSetParameters = nullptr;
    jmethodID engineWrap = nullptr;
    jmethodID engineUnwrap = nullptr;
    jmethodID engineGetHandshakeStatus = nullptr;
    jmethodID engineGetDelegatedTask = nullptr;
    jmethodID engineGetSession = nullptr;
    jmethodID engineCloseOutbound = nullptr;
    jmethodID engineCloseInbound = nullptr;
    jmethodID engineIsOutboundDone = nullptr;

    jclass    result = nullptr;
    jmethodID resultGetStatus = nullptr;
    jmethodID resultGetHandshakeStatus = nullptr;
    jmethodID resultBytesConsumed = nullptr;
    jmethodID resultBytesProduced = nullptr;

    jclass  handshakeStatus = nullptr;
    jobject notHandshaking = nullptr;
    jobject finished = nullptr;
    jobject needTask = nullptr;
    jobject needWrap = nullptr;
    jobject needUnwrap = nullptr;

    jclass  status = nullptr;
    jobject bufferUnderflow = nullptr;
    jobject bufferOverflow = nullptr;
    jobject closed = nullptr;

    jclass    parameters = nullptr;
    jmethodID parametersSetEndpointIdentification = nullptr;
    jmethodID parametersSetServerNames = nullptr;

    jclass    sniHostName = nullptr;
    jmethodID sniHostNameNew = nullptr;

    jclass    collections = nullptr;
    jmethodID collectionsSingletonList = nullptr;

    jclass    session = nullptr;
    jmethodID sessionGetPacketBufferSize = nullptr;
    jmethodID sessionGetApplicationBufferSize = nullptr;
    jmethodID sessionGetPeerCertificates = nullptr;

    jclass    certificate = nullptr;
    jmethodID certificateGetEncoded = nullptr;

    jclass    x509Certificate = nullptr;
    jmethodID x509GetNotAfter = nullptr;

    jclass    date = nullptr;
    jmethodID dateGetTime = nullptr;

    jclass    trustManagerFactory = nullptr;
    jmethodID trustManagerFactoryGetDefaultAlgorithm = nullptr;
    jmethodID trustManagerFactoryGetInstance = nullptr;
    jmethodID trustManagerFactoryInit = nullptr;
    jmethodID trustManagerFactoryGetTrustManagers = nullptr;

    jclass    keyManagerFactory = nullptr;
    jmethodID keyManagerFactoryGetDefaultAlgorithm = nullptr;
    jmethodID keyManagerFactoryGetInstance = nullptr;
    jmethodID keyManagerFactoryInit = nullptr;
    jmethodID keyManagerFactoryGetKeyManagers = nullptr;

    jclass    keyStore = nullptr;
    jmethodID keyStoreGetDefaultType = nullptr;
    jmethodID keyStoreGetInstance = nullptr;
    jmethodID keyStoreLoad = nullptr;
    jmethodID keyStoreSetCertificateEntry = nullptr;

    jclass    certificateFactory = nullptr;
    jmethodID certificateFactoryGetInstance = nullptr;
    jmethodID certificateFactoryGenerateCertificate = nullptr;

    jclass    byteArrayInputStream = nullptr;
    jmethodID byteArrayInputStreamNew = nullptr;

    jclass    string = nullptr;
    jmethodID stringToCharArray = nullptr;

    jclass    runnable = nullptr;
    jmethodID runnableRun = nullptr;

    jclass certificateException = nullptr;
    jclass certPathValidatorException = nullptr;
};

// Looks each name up and keeps a global reference to it, stopping at the first that fails: the VM permits no
// further call while the failure's exception is pending, so it is cleared and nothing else is asked.
class Lookup {
public:
    explicit Lookup(JNIEnv* env) noexcept : env_(env) {}

    jclass type(const char* name) noexcept {
        if (failed_) return nullptr;
        const jclass found = env_->FindClass(name);
        if (found == nullptr || jni::takeException(env_) != nullptr) return fail<jclass>();
        const auto kept = static_cast<jclass>(env_->NewGlobalRef(found));
        env_->DeleteLocalRef(found);
        if (kept == nullptr) return fail<jclass>();
        return kept;
    }

    jmethodID method(jclass owner, const char* name, const char* signature) noexcept {
        if (failed_) return nullptr;
        const jmethodID found = env_->GetMethodID(owner, name, signature);
        if (found == nullptr || jni::takeException(env_) != nullptr) return fail<jmethodID>();
        return found;
    }

    jmethodID staticMethod(jclass owner, const char* name, const char* signature) noexcept {
        if (failed_) return nullptr;
        const jmethodID found = env_->GetStaticMethodID(owner, name, signature);
        if (found == nullptr || jni::takeException(env_) != nullptr) return fail<jmethodID>();
        return found;
    }

    // The value of a static field holding an object, an enum constant's.
    jobject constant(jclass owner, const char* name, const char* signature) noexcept {
        if (failed_) return nullptr;
        const jfieldID field = env_->GetStaticFieldID(owner, name, signature);
        if (field == nullptr || jni::takeException(env_) != nullptr) return fail<jobject>();
        const jobject value = env_->GetStaticObjectField(owner, field);
        if (value == nullptr || jni::takeException(env_) != nullptr) return fail<jobject>();
        const jobject kept = env_->NewGlobalRef(value);
        env_->DeleteLocalRef(value);
        if (kept == nullptr) return fail<jobject>();
        return kept;
    }

    [[nodiscard]] bool failed() const noexcept { return failed_; }

private:
    template <class T>
    T fail() noexcept {
        static_cast<void>(jni::takeException(env_));
        failed_ = true;
        return nullptr;
    }

    JNIEnv* env_    = nullptr;
    bool    failed_ = false;
};

std::unique_ptr<const Java> lookUp(JNIEnv* env) {
    jni::LocalFrame frame(env);
    Lookup          find(env);
    auto            java = std::make_unique<Java>();
    Java&           j    = *java;

    j.sslContext            = find.type("javax/net/ssl/SSLContext");
    j.sslContextGetDefault  = find.staticMethod(j.sslContext, "getDefault", "()Ljavax/net/ssl/SSLContext;");
    j.sslContextGetInstance = find.staticMethod(j.sslContext, "getInstance",
                                                "(Ljava/lang/String;)Ljavax/net/ssl/SSLContext;");
    j.sslContextInit        = find.method(j.sslContext, "init",
                                          "([Ljavax/net/ssl/KeyManager;[Ljavax/net/ssl/TrustManager;"
                                          "Ljava/security/SecureRandom;)V");
    j.sslContextCreateEngine = find.method(j.sslContext, "createSSLEngine",
                                           "(Ljava/lang/String;I)Ljavax/net/ssl/SSLEngine;");
    j.sslContextCreateServerEngine = find.method(j.sslContext, "createSSLEngine", "()Ljavax/net/ssl/SSLEngine;");

    j.sslEngine                = find.type("javax/net/ssl/SSLEngine");
    j.engineSetUseClientMode   = find.method(j.sslEngine, "setUseClientMode", "(Z)V");
    j.engineGetParameters      = find.method(j.sslEngine, "getSSLParameters", "()Ljavax/net/ssl/SSLParameters;");
    j.engineSetParameters      = find.method(j.sslEngine, "setSSLParameters", "(Ljavax/net/ssl/SSLParameters;)V");
    j.engineWrap               = find.method(j.sslEngine, "wrap",
                                             "(Ljava/nio/ByteBuffer;Ljava/nio/ByteBuffer;)Ljavax/net/ssl/SSLEngineResult;");
    j.engineUnwrap             = find.method(j.sslEngine, "unwrap",
                                             "(Ljava/nio/ByteBuffer;Ljava/nio/ByteBuffer;)Ljavax/net/ssl/SSLEngineResult;");
    j.engineGetHandshakeStatus = find.method(j.sslEngine, "getHandshakeStatus",
                                             "()Ljavax/net/ssl/SSLEngineResult$HandshakeStatus;");
    j.engineGetDelegatedTask   = find.method(j.sslEngine, "getDelegatedTask", "()Ljava/lang/Runnable;");
    j.engineGetSession         = find.method(j.sslEngine, "getSession", "()Ljavax/net/ssl/SSLSession;");
    j.engineCloseOutbound      = find.method(j.sslEngine, "closeOutbound", "()V");
    j.engineCloseInbound       = find.method(j.sslEngine, "closeInbound", "()V");
    j.engineIsOutboundDone     = find.method(j.sslEngine, "isOutboundDone", "()Z");

    j.result                   = find.type("javax/net/ssl/SSLEngineResult");
    j.resultGetStatus          = find.method(j.result, "getStatus", "()Ljavax/net/ssl/SSLEngineResult$Status;");
    j.resultGetHandshakeStatus = find.method(j.result, "getHandshakeStatus",
                                             "()Ljavax/net/ssl/SSLEngineResult$HandshakeStatus;");
    j.resultBytesConsumed      = find.method(j.result, "bytesConsumed", "()I");
    j.resultBytesProduced      = find.method(j.result, "bytesProduced", "()I");

    constexpr const char* kHandshakeStatus = "Ljavax/net/ssl/SSLEngineResult$HandshakeStatus;";
    j.handshakeStatus = find.type("javax/net/ssl/SSLEngineResult$HandshakeStatus");
    j.notHandshaking  = find.constant(j.handshakeStatus, "NOT_HANDSHAKING", kHandshakeStatus);
    j.finished        = find.constant(j.handshakeStatus, "FINISHED", kHandshakeStatus);
    j.needTask        = find.constant(j.handshakeStatus, "NEED_TASK", kHandshakeStatus);
    j.needWrap        = find.constant(j.handshakeStatus, "NEED_WRAP", kHandshakeStatus);
    j.needUnwrap      = find.constant(j.handshakeStatus, "NEED_UNWRAP", kHandshakeStatus);

    constexpr const char* kStatus = "Ljavax/net/ssl/SSLEngineResult$Status;";
    j.status          = find.type("javax/net/ssl/SSLEngineResult$Status");
    j.bufferUnderflow = find.constant(j.status, "BUFFER_UNDERFLOW", kStatus);
    j.bufferOverflow  = find.constant(j.status, "BUFFER_OVERFLOW", kStatus);
    j.closed          = find.constant(j.status, "CLOSED", kStatus);

    j.parameters = find.type("javax/net/ssl/SSLParameters");
    j.parametersSetEndpointIdentification =
        find.method(j.parameters, "setEndpointIdentificationAlgorithm", "(Ljava/lang/String;)V");
    j.parametersSetServerNames = find.method(j.parameters, "setServerNames", "(Ljava/util/List;)V");

    j.sniHostName    = find.type("javax/net/ssl/SNIHostName");
    j.sniHostNameNew = find.method(j.sniHostName, "<init>", "(Ljava/lang/String;)V");

    j.collections              = find.type("java/util/Collections");
    j.collectionsSingletonList = find.staticMethod(j.collections, "singletonList",
                                                   "(Ljava/lang/Object;)Ljava/util/List;");

    j.session                         = find.type("javax/net/ssl/SSLSession");
    j.sessionGetPacketBufferSize      = find.method(j.session, "getPacketBufferSize", "()I");
    j.sessionGetApplicationBufferSize = find.method(j.session, "getApplicationBufferSize", "()I");
    j.sessionGetPeerCertificates      = find.method(j.session, "getPeerCertificates",
                                                    "()[Ljava/security/cert/Certificate;");

    j.certificate           = find.type("java/security/cert/Certificate");
    j.certificateGetEncoded = find.method(j.certificate, "getEncoded", "()[B");

    j.x509Certificate = find.type("java/security/cert/X509Certificate");
    j.x509GetNotAfter = find.method(j.x509Certificate, "getNotAfter", "()Ljava/util/Date;");

    j.date        = find.type("java/util/Date");
    j.dateGetTime = find.method(j.date, "getTime", "()J");

    j.trustManagerFactory = find.type("javax/net/ssl/TrustManagerFactory");
    j.trustManagerFactoryGetDefaultAlgorithm =
        find.staticMethod(j.trustManagerFactory, "getDefaultAlgorithm", "()Ljava/lang/String;");
    j.trustManagerFactoryGetInstance = find.staticMethod(j.trustManagerFactory, "getInstance",
                                                         "(Ljava/lang/String;)Ljavax/net/ssl/TrustManagerFactory;");
    j.trustManagerFactoryInit = find.method(j.trustManagerFactory, "init", "(Ljava/security/KeyStore;)V");
    j.trustManagerFactoryGetTrustManagers =
        find.method(j.trustManagerFactory, "getTrustManagers", "()[Ljavax/net/ssl/TrustManager;");

    j.keyManagerFactory = find.type("javax/net/ssl/KeyManagerFactory");
    j.keyManagerFactoryGetDefaultAlgorithm =
        find.staticMethod(j.keyManagerFactory, "getDefaultAlgorithm", "()Ljava/lang/String;");
    j.keyManagerFactoryGetInstance = find.staticMethod(j.keyManagerFactory, "getInstance",
                                                       "(Ljava/lang/String;)Ljavax/net/ssl/KeyManagerFactory;");
    j.keyManagerFactoryInit = find.method(j.keyManagerFactory, "init", "(Ljava/security/KeyStore;[C)V");
    j.keyManagerFactoryGetKeyManagers =
        find.method(j.keyManagerFactory, "getKeyManagers", "()[Ljavax/net/ssl/KeyManager;");

    j.keyStore               = find.type("java/security/KeyStore");
    j.keyStoreGetDefaultType = find.staticMethod(j.keyStore, "getDefaultType", "()Ljava/lang/String;");
    j.keyStoreGetInstance    = find.staticMethod(j.keyStore, "getInstance",
                                                 "(Ljava/lang/String;)Ljava/security/KeyStore;");
    j.keyStoreLoad           = find.method(j.keyStore, "load", "(Ljava/io/InputStream;[C)V");
    j.keyStoreSetCertificateEntry =
        find.method(j.keyStore, "setCertificateEntry", "(Ljava/lang/String;Ljava/security/cert/Certificate;)V");

    j.certificateFactory            = find.type("java/security/cert/CertificateFactory");
    j.certificateFactoryGetInstance = find.staticMethod(j.certificateFactory, "getInstance",
                                                        "(Ljava/lang/String;)Ljava/security/cert/CertificateFactory;");
    j.certificateFactoryGenerateCertificate = find.method(
        j.certificateFactory, "generateCertificate", "(Ljava/io/InputStream;)Ljava/security/cert/Certificate;");

    j.byteArrayInputStream    = find.type("java/io/ByteArrayInputStream");
    j.byteArrayInputStreamNew = find.method(j.byteArrayInputStream, "<init>", "([B)V");

    j.string            = find.type("java/lang/String");
    j.stringToCharArray = find.method(j.string, "toCharArray", "()[C");

    j.runnable    = find.type("java/lang/Runnable");
    j.runnableRun = find.method(j.runnable, "run", "()V");

    j.certificateException       = find.type("java/security/cert/CertificateException");
    j.certPathValidatorException = find.type("java/security/cert/CertPathValidatorException");

    if (find.failed()) return nullptr;
    return java;
}

// The table, built by the first call that has an environment. Null when there is no environment, or when a class
// or method the provider documents is missing from this device.
const Java* classes(JNIEnv* env) {
    if (env == nullptr) return nullptr;
    static const std::unique_ptr<const Java> table = lookUp(env);
    return table.get();
}

// Takes the exception a call left pending and answers what it means for the surface: Ok when nothing was thrown,
// Untrusted when anything in its chain says a certificate was not accepted, Other for anything else. A failed
// path validation is not itself a CertificateException, so both are named.
Status thrown(JNIEnv* env, const Java& java) {
    const jthrowable exception = jni::takeException(env);
    if (exception == nullptr) return Status::Ok;
    const bool untrusted =
        jni::causedBy(env, exception, {java.certificateException, java.certPathValidatorException});
    env->DeleteLocalRef(exception);
    return untrusted ? Status::Untrusted : Status::Other;
}

// What the provider says it needs next.
enum class Need { Nothing, Finished, Task, Wrap, Unwrap };

Need needOf(JNIEnv* env, const Java& java, jobject handshakeStatus) {
    if (env->IsSameObject(handshakeStatus, java.notHandshaking)) return Need::Nothing;
    if (env->IsSameObject(handshakeStatus, java.finished)) return Need::Finished;
    if (env->IsSameObject(handshakeStatus, java.needTask)) return Need::Task;
    if (env->IsSameObject(handshakeStatus, java.needWrap)) return Need::Wrap;
    return Need::Unwrap;
}

// How one wrap or unwrap went.
enum class Outcome { Ok, Underflow, Closed };

struct Pass {
    Status      failure  = Status::Ok;  // Ok when the call returned; what its exception means when it threw
    Outcome     outcome  = Outcome::Ok;
    Need        need     = Need::Nothing;
    std::size_t consumed = 0;
    std::size_t produced = 0;
};

}  // namespace

struct TlsStream::State {
    std::unique_ptr<Stream> owned;

    jobject engine  = nullptr;  // the SSLEngine, a global reference
    jobject context = nullptr;  // the SSLContext built for this stream alone; the system's default is not held

    std::vector<std::byte> inbound;   // ciphertext taken off the carrier, not yet consumed
    std::vector<std::byte> unsent;    // ciphertext the provider produced, not yet put on the carrier
    std::vector<std::byte> plain;     // plaintext decrypted, not yet asked for
    std::size_t            owed = 0;  // plaintext already encrypted, not yet reported sent

    // How large the provider's records and their contents can be, which its session answers.
    std::size_t packetSize      = kHop;
    std::size_t applicationSize = kHop;

    std::vector<Certificate> pinned;
    bool                     isClient = false;

    bool started   = false;  // the provider has been called at least once
    bool completed = false;  // the provider is done; the last flight may still be in hand
    bool vetted    = false;  // the peer's certificate has been judged, once
    bool settled   = false;
    bool closed    = false;
    bool refused   = false;  // the peer presented a certificate this side rejects

    ~State();
};

namespace {

// Put whatever the provider has produced onto the carrier, keeping anything the carrier would not take.
Status flush(TlsStream::State& state) {
    while (!state.unsent.empty()) {
        const Transfer moved = state.owned->send(std::span<const std::byte>{state.unsent});
        if (moved.bytes > 0) {
            state.unsent.erase(state.unsent.begin(), state.unsent.begin() + static_cast<std::ptrdiff_t>(moved.bytes));
        }
        if (moved.status == Status::Closed) {
            state.closed = true;
            return Status::Closed;
        }
        if (moved.status != Status::Ok) return moved.status;
        // Ok having moved nothing would otherwise spin here; treat it as the carrier being full.
        if (moved.bytes == 0) return Status::WouldBlock;
    }
    return Status::Ok;
}

// Take what the carrier has. A record that arrived in pieces sits in the buffer until the rest of it does, which
// is the stream contract holding through the layer.
Transfer fill(TlsStream::State& state) {
    std::array<std::byte, kHop> hop{};
    const Transfer              moved = state.owned->receive(hop);
    if (moved.bytes > 0) state.inbound.insert(state.inbound.end(), hop.data(), hop.data() + moved.bytes);
    if (moved.status == Status::Closed) state.closed = true;
    return moved;
}

// Reads the record sizes from the provider's session: a network buffer holds one whole record, and an application
// buffer the plaintext of one.
bool readSizes(JNIEnv* env, const Java& java, TlsStream::State& state) {
    jni::LocalFrame frame(env);
    const jobject   session = env->CallObjectMethod(state.engine, java.engineGetSession);
    if (thrown(env, java) != Status::Ok || session == nullptr) return false;
    const jint packet      = env->CallIntMethod(session, java.sessionGetPacketBufferSize);
    const jint application = env->CallIntMethod(session, java.sessionGetApplicationBufferSize);
    if (thrown(env, java) != Status::Ok || packet <= 0 || application <= 0) return false;
    state.packetSize      = static_cast<std::size_t>(packet);
    state.applicationSize = static_cast<std::size_t>(application);
    return true;
}

// One wrap or unwrap of `source`, appending what it produced to `into`. A destination too small for the result is
// grown and the call repeated, which is the provider's own rule: the call consumed nothing.
Pass run(JNIEnv* env, const Java& java, TlsStream::State& state, bool wrapping, std::span<const std::byte> source,
         std::vector<std::byte>& into) {
    Pass        pass;
    std::size_t room = wrapping ? state.packetSize : state.applicationSize;

    constexpr int kMostGrowths = 4;
    for (int growth = 0; growth <= kMostGrowths; ++growth) {
        jni::LocalFrame        frame(env);
        std::vector<std::byte> out(room);
        // The provider only reads its source, wrapping or unwrapping.
        const jobject from = jni::directBuffer(env, {const_cast<std::byte*>(source.data()), source.size()});
        const jobject to   = jni::directBuffer(env, out);
        if (from == nullptr || to == nullptr) {
            pass.failure = Status::Other;
            return pass;
        }

        const jobject result =
            env->CallObjectMethod(state.engine, wrapping ? java.engineWrap : java.engineUnwrap, from, to);
        if (const Status failure = thrown(env, java); failure != Status::Ok || result == nullptr) {
            pass.failure = failure != Status::Ok ? failure : Status::Other;
            return pass;
        }

        const jobject status    = env->CallObjectMethod(result, java.resultGetStatus);
        const jobject handshake = env->CallObjectMethod(result, java.resultGetHandshakeStatus);
        const jint    consumed  = env->CallIntMethod(result, java.resultBytesConsumed);
        const jint    produced  = env->CallIntMethod(result, java.resultBytesProduced);
        if (thrown(env, java) != Status::Ok) {
            pass.failure = Status::Other;
            return pass;
        }

        if (env->IsSameObject(status, java.bufferOverflow)) {
            if (!readSizes(env, java, state)) break;
            room = std::max(wrapping ? state.packetSize : state.applicationSize, room * 2);
            continue;
        }

        pass.outcome  = env->IsSameObject(status, java.bufferUnderflow) ? Outcome::Underflow
                        : env->IsSameObject(status, java.closed)        ? Outcome::Closed
                                                                        : Outcome::Ok;
        pass.need     = needOf(env, java, handshake);
        pass.consumed = static_cast<std::size_t>(std::max(consumed, jint{0}));
        pass.produced = std::min(static_cast<std::size_t>(std::max(produced, jint{0})), out.size());
        into.insert(into.end(), out.begin(), out.begin() + static_cast<std::ptrdiff_t>(pass.produced));
        return pass;
    }
    pass.failure = Status::Other;
    return pass;
}

// What the provider needs next, asked of the engine rather than of a result.
Need currentNeed(JNIEnv* env, const Java& java, TlsStream::State& state, bool& broke) {
    jni::LocalFrame frame(env);
    const jobject   handshake = env->CallObjectMethod(state.engine, java.engineGetHandshakeStatus);
    broke                     = thrown(env, java) != Status::Ok || handshake == nullptr;
    return broke ? Need::Nothing : needOf(env, java, handshake);
}

// The work the provider hands out to run on a thread of the caller's choosing — here, the calling thread.
Status runTasks(JNIEnv* env, const Java& java, TlsStream::State& state) {
    constexpr int kMostTasks = 64;
    for (int i = 0; i < kMostTasks; ++i) {
        jni::LocalFrame frame(env);
        const jobject   task = env->CallObjectMethod(state.engine, java.engineGetDelegatedTask);
        if (const Status failure = thrown(env, java); failure != Status::Ok) return failure;
        if (task == nullptr) return Status::Ok;
        env->CallVoidMethod(task, java.runnableRun);
        if (const Status failure = thrown(env, java); failure != Status::Ok) return failure;
    }
    return Status::Ok;
}

// Says this side is done: the close message is produced and put on the carrier as far as the carrier takes it.
// A peer that does not get it learns from the carrier going away instead.
void closeOutbound(JNIEnv* env, const Java& java, TlsStream::State& state) {
    env->CallVoidMethod(state.engine, java.engineCloseOutbound);
    if (thrown(env, java) != Status::Ok) return;

    constexpr int kMostPasses = 4;
    for (int i = 0; i < kMostPasses; ++i) {
        const jboolean done = env->CallBooleanMethod(state.engine, java.engineIsOutboundDone);
        if (thrown(env, java) != Status::Ok || done) break;
        const Pass pass = run(env, java, state, true, {}, state.unsent);
        if (pass.failure != Status::Ok || pass.produced == 0) break;
    }
    static_cast<void>(flush(state));
}

// The carrier ended with no close message from the peer. The provider is told, and the exception it answers a
// truncated stream with is cleared: the stream is closed either way.
void endOfStream(JNIEnv* env, const Java& java, TlsStream::State& state) {
    jni::LocalFrame frame(env);
    env->CallVoidMethod(state.engine, java.engineCloseInbound);
    static_cast<void>(thrown(env, java));
}

// The trust decision for a pinned peer, taken here rather than by the provider: the peer's own certificate must
// be byte for byte one of the pins. With nothing pinned the provider has already judged the chain against the
// system store and the host name during the handshake, and a peer it accepted is acceptable.
bool peerIsAcceptable(JNIEnv* env, const Java& java, TlsStream::State& state) {
    if (state.pinned.empty()) return true;

    jni::LocalFrame frame(env);
    const jobject   session = env->CallObjectMethod(state.engine, java.engineGetSession);
    if (thrown(env, java) != Status::Ok || session == nullptr) return false;
    const auto chain = static_cast<jobjectArray>(env->CallObjectMethod(session, java.sessionGetPeerCertificates));
    if (thrown(env, java) != Status::Ok || chain == nullptr || env->GetArrayLength(chain) == 0) return false;
    const jobject leaf = env->GetObjectArrayElement(chain, 0);
    if (jni::takeException(env) != nullptr || leaf == nullptr) return false;
    const auto encoded = static_cast<jbyteArray>(env->CallObjectMethod(leaf, java.certificateGetEncoded));
    if (thrown(env, java) != Status::Ok || encoded == nullptr) return false;

    const std::vector<std::byte> der = jni::fromJava(env, encoded);
    return std::any_of(state.pinned.begin(), state.pinned.end(), [&der](const Certificate& one) { return one == der; });
}

// A refusal: this side says it is done and the verdict holds on every later call.
Status refuse(JNIEnv* env, const Java& java, TlsStream::State& state) {
    state.refused = true;
    jni::LocalFrame frame(env);
    closeOutbound(env, java, state);
    return Status::Untrusted;
}

// What a failed call during the handshake answers. A refusal is remembered, since it does not change.
Status failed(TlsStream::State& state, Status failure) {
    if (failure == Status::Untrusted) state.refused = true;
    return failure;
}

// A Java string, or null with nothing pending.
jstring javaString(JNIEnv* env, const char* text) { return jni::toJava(env, std::string{text}); }

// The certificate `der` encodes, as Java's own object. Null when it does not parse.
jobject certificateFrom(JNIEnv* env, const Java& java, std::span<const std::byte> der) {
    const jstring kind = javaString(env, "X.509");
    if (kind == nullptr) return nullptr;
    const jobject factory =
        env->CallStaticObjectMethod(java.certificateFactory, java.certificateFactoryGetInstance, kind);
    if (thrown(env, java) != Status::Ok || factory == nullptr) return nullptr;
    const jbyteArray bytes = jni::toJava(env, der);
    if (bytes == nullptr) return nullptr;
    const jobject input = env->NewObject(java.byteArrayInputStream, java.byteArrayInputStreamNew, bytes);
    if (thrown(env, java) != Status::Ok || input == nullptr) return nullptr;
    const jobject made = env->CallObjectMethod(factory, java.certificateFactoryGenerateCertificate, input);
    if (thrown(env, java) != Status::Ok) return nullptr;
    return made;
}

// A context whose only trust material is the pinned certificates, so the provider lets a handshake reach a
// certificate no public authority signed and this file decides at the end of it.
jobject pinnedContext(JNIEnv* env, const Java& java, const std::vector<Certificate>& pinned) {
    const jobject type = env->CallStaticObjectMethod(java.keyStore, java.keyStoreGetDefaultType);
    if (thrown(env, java) != Status::Ok || type == nullptr) return nullptr;
    const jobject store = env->CallStaticObjectMethod(java.keyStore, java.keyStoreGetInstance, type);
    if (thrown(env, java) != Status::Ok || store == nullptr) return nullptr;
    env->CallVoidMethod(store, java.keyStoreLoad, nullptr, nullptr);  // an empty store, held in memory
    if (thrown(env, java) != Status::Ok) return nullptr;

    for (std::size_t i = 0; i < pinned.size(); ++i) {
        jni::LocalFrame frame(env);
        const jobject   certificate = certificateFrom(env, java, pinned[i]);
        const jstring   alias       = jni::toJava(env, "pin" + std::to_string(i));
        if (certificate == nullptr || alias == nullptr) return nullptr;
        env->CallVoidMethod(store, java.keyStoreSetCertificateEntry, alias, certificate);
        if (thrown(env, java) != Status::Ok) return nullptr;
    }

    const jobject algorithm =
        env->CallStaticObjectMethod(java.trustManagerFactory, java.trustManagerFactoryGetDefaultAlgorithm);
    if (thrown(env, java) != Status::Ok || algorithm == nullptr) return nullptr;
    const jobject factory =
        env->CallStaticObjectMethod(java.trustManagerFactory, java.trustManagerFactoryGetInstance, algorithm);
    if (thrown(env, java) != Status::Ok || factory == nullptr) return nullptr;
    env->CallVoidMethod(factory, java.trustManagerFactoryInit, store);
    if (thrown(env, java) != Status::Ok) return nullptr;
    const jobject managers = env->CallObjectMethod(factory, java.trustManagerFactoryGetTrustManagers);
    if (thrown(env, java) != Status::Ok || managers == nullptr) return nullptr;

    const jstring protocol = javaString(env, "TLS");
    if (protocol == nullptr) return nullptr;
    const jobject context = env->CallStaticObjectMethod(java.sslContext, java.sslContextGetInstance, protocol);
    if (thrown(env, java) != Status::Ok || context == nullptr) return nullptr;
    env->CallVoidMethod(context, java.sslContextInit, nullptr, managers, nullptr);
    if (thrown(env, java) != Status::Ok) return nullptr;
    return context;
}

// A context presenting the identity in a PKCS#12 container, read from memory into memory.
jobject identityContext(JNIEnv* env, const Java& java, const TlsServerConfig& presenting) {
    const jstring type = javaString(env, "PKCS12");
    if (type == nullptr) return nullptr;
    const jobject store = env->CallStaticObjectMethod(java.keyStore, java.keyStoreGetInstance, type);
    if (thrown(env, java) != Status::Ok || store == nullptr) return nullptr;

    const jstring secret = jni::toJava(env, presenting.password);
    if (secret == nullptr) return nullptr;
    const jobject characters = env->CallObjectMethod(secret, java.stringToCharArray);
    if (thrown(env, java) != Status::Ok || characters == nullptr) return nullptr;

    const jbyteArray container = jni::toJava(env, presenting.identity);
    if (container == nullptr) return nullptr;
    const jobject input = env->NewObject(java.byteArrayInputStream, java.byteArrayInputStreamNew, container);
    if (thrown(env, java) != Status::Ok || input == nullptr) return nullptr;
    env->CallVoidMethod(store, java.keyStoreLoad, input, characters);
    if (thrown(env, java) != Status::Ok) return nullptr;

    const jobject algorithm =
        env->CallStaticObjectMethod(java.keyManagerFactory, java.keyManagerFactoryGetDefaultAlgorithm);
    if (thrown(env, java) != Status::Ok || algorithm == nullptr) return nullptr;
    const jobject factory =
        env->CallStaticObjectMethod(java.keyManagerFactory, java.keyManagerFactoryGetInstance, algorithm);
    if (thrown(env, java) != Status::Ok || factory == nullptr) return nullptr;
    env->CallVoidMethod(factory, java.keyManagerFactoryInit, store, characters);
    if (thrown(env, java) != Status::Ok) return nullptr;
    const jobject managers = env->CallObjectMethod(factory, java.keyManagerFactoryGetKeyManagers);
    if (thrown(env, java) != Status::Ok || managers == nullptr) return nullptr;

    const jstring protocol = javaString(env, "TLS");
    if (protocol == nullptr) return nullptr;
    const jobject context = env->CallStaticObjectMethod(java.sslContext, java.sslContextGetInstance, protocol);
    if (thrown(env, java) != Status::Ok || context == nullptr) return nullptr;
    env->CallVoidMethod(context, java.sslContextInit, managers, nullptr, nullptr);
    if (thrown(env, java) != Status::Ok) return nullptr;
    return context;
}

// Keeps the engine and the context for the stream's life and reads the record sizes.
Status keep(JNIEnv* env, const Java& java, TlsStream::State& state, jobject engine, jobject context) {
    state.engine = env->NewGlobalRef(engine);
    if (state.engine == nullptr) return Status::Other;
    if (context != nullptr) {
        state.context = env->NewGlobalRef(context);
        if (state.context == nullptr) return Status::Other;
    }
    return readSizes(env, java, state) ? Status::Ok : Status::Other;
}

// The parameters a client is given before the first call, which is when the provider reads them: the host name as
// the server name extension, so a host serving several names presents the right certificate, and with nothing
// pinned the host name checked against the certificate during the handshake.
Status configureClient(JNIEnv* env, const Java& java, jobject engine, const TlsClientConfig& accepting) {
    env->CallVoidMethod(engine, java.engineSetUseClientMode, JNI_TRUE);
    if (thrown(env, java) != Status::Ok) return Status::Other;

    const jobject parameters = env->CallObjectMethod(engine, java.engineGetParameters);
    if (thrown(env, java) != Status::Ok || parameters == nullptr) return Status::Other;

    if (accepting.pinned.empty()) {
        const jstring https = javaString(env, "HTTPS");
        if (https == nullptr) return Status::Other;
        env->CallVoidMethod(parameters, java.parametersSetEndpointIdentification, https);
        if (thrown(env, java) != Status::Ok) return Status::Other;
    }
    if (!accepting.hostname.empty()) {
        const jstring host = jni::toJava(env, accepting.hostname);
        if (host == nullptr) return Status::Other;
        const jobject name = env->NewObject(java.sniHostName, java.sniHostNameNew, host);
        if (thrown(env, java) != Status::Ok || name == nullptr) return Status::Other;
        const jobject names = env->CallStaticObjectMethod(java.collections, java.collectionsSingletonList, name);
        if (thrown(env, java) != Status::Ok || names == nullptr) return Status::Other;
        env->CallVoidMethod(parameters, java.parametersSetServerNames, names);
        if (thrown(env, java) != Status::Ok) return Status::Other;
    }

    env->CallVoidMethod(engine, java.engineSetParameters, parameters);
    if (thrown(env, java) != Status::Ok) return Status::Other;
    return Status::Ok;
}

}  // namespace

// Defined here rather than in the class: closing tells the peer this side is done, and that needs the carrier and
// the flush above it.
TlsStream::State::~State() {
    JNIEnv* const env  = jni::environment();
    const Java*   java = classes(env);
    if (java == nullptr) return;

    jni::LocalFrame frame(env);
    if (engine != nullptr && settled && !closed) closeOutbound(env, *java, *this);
    if (engine != nullptr) env->DeleteGlobalRef(engine);
    if (context != nullptr) env->DeleteGlobalRef(context);
}

TlsStream::TlsStream()  = default;
TlsStream::~TlsStream() = default;

// Written out rather than defaulted: the base declares a destructor, which suppresses its own move operations, so
// a defaulted move here would resolve to the base's deleted copy. The base carries no state, so default-
// constructing it and moving the handshake state across is the whole job.
TlsStream::TlsStream(TlsStream&& other) noexcept : state_(std::move(other.state_)) {}

TlsStream& TlsStream::operator=(TlsStream&& other) noexcept {
    if (this != &other) state_ = std::move(other.state_);
    return *this;
}

Secured tlsClient(std::unique_ptr<Stream> over, const TlsClientConfig& accepting) {
    if (over == nullptr) return Secured{.status = Status::Closed, .stream = nullptr};

    JNIEnv* const env  = jni::environment();
    const Java*   java = classes(env);
    if (java == nullptr) return Secured{.status = Status::Other, .stream = nullptr};
    jni::LocalFrame frame(env);

    auto state      = std::make_unique<TlsStream::State>();
    state->owned    = std::move(over);
    state->isClient = true;
    state->pinned   = accepting.pinned;

    // Nothing pinned: the device's system trust store, through the provider's default context.
    jobject context = nullptr;
    if (accepting.pinned.empty()) {
        context = env->CallStaticObjectMethod(java->sslContext, java->sslContextGetDefault);
        if (thrown(env, *java) != Status::Ok) context = nullptr;
    } else {
        context = pinnedContext(env, *java, accepting.pinned);
    }
    if (context == nullptr) return Secured{.status = Status::Other, .stream = nullptr};

    // The peer's name and port are advisory to the provider, which authenticates neither; this side has no port.
    const jstring host = accepting.hostname.empty() ? nullptr : jni::toJava(env, accepting.hostname);
    if (!accepting.hostname.empty() && host == nullptr) return Secured{.status = Status::Other, .stream = nullptr};
    const jobject engine = env->CallObjectMethod(context, java->sslContextCreateEngine, host, jint{0});
    if (thrown(env, *java) != Status::Ok || engine == nullptr) {
        return Secured{.status = Status::Other, .stream = nullptr};
    }
    if (configureClient(env, *java, engine, accepting) != Status::Ok) {
        return Secured{.status = Status::Other, .stream = nullptr};
    }
    const jobject held = accepting.pinned.empty() ? nullptr : context;
    if (keep(env, *java, *state, engine, held) != Status::Ok) return Secured{.status = Status::Other, .stream = nullptr};

    auto stream    = std::make_unique<TlsStream>();
    stream->state_ = std::move(state);
    return Secured{.status = Status::Ok, .stream = std::move(stream)};
}

Secured tlsServer(std::unique_ptr<Stream> over, const TlsServerConfig& presenting) {
    if (over == nullptr) return Secured{.status = Status::Closed, .stream = nullptr};

    JNIEnv* const env  = jni::environment();
    const Java*   java = classes(env);
    if (java == nullptr) return Secured{.status = Status::Other, .stream = nullptr};
    jni::LocalFrame frame(env);

    auto state   = std::make_unique<TlsStream::State>();
    state->owned = std::move(over);

    const jobject context = identityContext(env, *java, presenting);
    if (context == nullptr) return Secured{.status = Status::Other, .stream = nullptr};
    const jobject engine = env->CallObjectMethod(context, java->sslContextCreateServerEngine);
    if (thrown(env, *java) != Status::Ok || engine == nullptr) {
        return Secured{.status = Status::Other, .stream = nullptr};
    }
    env->CallVoidMethod(engine, java->engineSetUseClientMode, JNI_FALSE);
    if (thrown(env, *java) != Status::Ok) return Secured{.status = Status::Other, .stream = nullptr};
    if (keep(env, *java, *state, engine, context) != Status::Ok) {
        return Secured{.status = Status::Other, .stream = nullptr};
    }

    auto stream    = std::make_unique<TlsStream>();
    stream->state_ = std::move(state);
    return Secured{.status = Status::Ok, .stream = std::move(stream)};
}

Status TlsStream::handshake(std::chrono::milliseconds timeout) {
    if (state_ == nullptr) return Status::Closed;
    if (state_->settled) return Status::Ok;
    if (state_->refused) return Status::Untrusted;

    JNIEnv* const env  = jni::environment();
    const Java*   java = classes(env);
    if (java == nullptr) return Status::Other;
    State& state = *state_;

    const auto deadline = std::chrono::steady_clock::now() + timeout;
    for (;;) {
        if (state.completed) {
            // The provider is done. The peer's certificate is judged before anything else, so a refusal is
            // reached without this side's last flight ever going out.
            if (state.isClient && !state.vetted) {
                state.vetted = true;
                if (!peerIsAcceptable(env, *java, state)) return refuse(env, *java, state);
            }

            const Status put = flush(state);
            if (put == Status::Closed) return Status::Closed;
            // The last flight is still in hand, so the peer cannot settle yet either. Calling again resumes here.
            if (put != Status::Ok) return Status::WouldBlock;
            state.settled = true;
            return Status::Ok;
        }

        // A client opens the conversation; a server has nothing to say until the client has spoken. The first
        // call begins the handshake.
        Need need = state.isClient ? Need::Wrap : Need::Unwrap;
        if (state.started) {
            bool asked = false;
            need       = currentNeed(env, *java, state, asked);
            if (asked) return Status::Other;
        }

        if (state.started && (need == Need::Nothing || need == Need::Finished)) {
            state.completed = true;
            continue;
        }

        if (need == Need::Task) {
            if (const Status ran = runTasks(env, *java, state); ran != Status::Ok) return failed(state, ran);
            continue;
        }

        if (need == Need::Wrap) {
            const Pass pass = run(env, *java, state, true, {}, state.unsent);
            state.started   = true;
            if (pass.failure != Status::Ok) return failed(state, pass.failure);
            if (pass.outcome == Outcome::Closed) {
                state.closed = true;
                return Status::Closed;
            }
            // What that produced stays in hand until the peer has been judged, which the top of this loop does.
            if (pass.need == Need::Finished) {
                state.completed = true;
                continue;
            }
            // Otherwise it goes out before anything else: the peer cannot answer bytes it has not been given.
            const Status put = flush(state);
            if (put == Status::Closed) return Status::Closed;
            if (put != Status::Ok) return Status::WouldBlock;
            continue;
        }

        if (!state.inbound.empty()) {
            const Pass pass = run(env, *java, state, false, state.inbound, state.plain);
            state.started   = true;
            if (pass.failure != Status::Ok) return failed(state, pass.failure);
            state.inbound.erase(state.inbound.begin(),
                                state.inbound.begin() +
                                    static_cast<std::ptrdiff_t>(std::min(pass.consumed, state.inbound.size())));
            if (pass.outcome == Outcome::Closed) {
                state.closed = true;
                return Status::Closed;
            }
            if (pass.need == Need::Finished) {
                state.completed = true;
                continue;
            }
            if (pass.outcome != Outcome::Underflow &&
                (pass.consumed > 0 || pass.produced > 0 || pass.need != Need::Unwrap)) {
                continue;
            }
        }

        const Transfer got = fill(state);
        if (got.status == Status::Closed) return Status::Closed;
        if (got.status != Status::Ok && got.status != Status::WouldBlock) return got.status;
        if (got.bytes > 0) continue;

        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) return Status::WouldBlock;
        const auto   remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
        const Status ready     = state.owned->waitReadable(remaining);
        if (ready == Status::TimedOut) return Status::WouldBlock;
        if (ready != Status::Ok) return ready;
    }
}

bool TlsStream::settled() const noexcept { return state_ != nullptr && state_->settled; }

Transfer TlsStream::send(std::span<const std::byte> bytes) {
    if (state_ == nullptr) return Transfer{.status = Status::Closed, .bytes = 0};
    if (!state_->settled) return Transfer{.status = Status::WouldBlock, .bytes = 0};
    State& state = *state_;

    // Ciphertext from an earlier call goes out before any more plaintext is taken.
    const Status put = flush(state);
    if (put == Status::Closed) return Transfer{.status = Status::Closed, .bytes = 0};

    // Bytes encrypted on an earlier call are reported sent once, here, at the point their ciphertext has actually
    // left. The caller retried with them at the front of its remainder, which is why nothing new is taken in the
    // same breath.
    if (state.owed > 0) {
        if (put != Status::Ok) return Transfer{.status = Status::WouldBlock, .bytes = 0};
        const std::size_t honored = state.owed;
        state.owed                = 0;
        return Transfer{.status = Status::Ok, .bytes = honored};
    }
    if (put != Status::Ok) return Transfer{.status = put, .bytes = 0};

    JNIEnv* const env  = jni::environment();
    const Java*   java = classes(env);
    if (java == nullptr) return Transfer{.status = Status::Other, .bytes = 0};

    std::size_t sent = 0;
    while (sent < bytes.size()) {
        const Pass pass = run(env, *java, state, true, bytes.subspan(sent), state.unsent);
        if (pass.failure != Status::Ok) {
            return Transfer{.status = sent > 0 ? Status::Ok : Status::Other, .bytes = sent};
        }
        if (pass.outcome == Outcome::Closed) {
            state.closed = true;
            return Transfer{.status = Status::Closed, .bytes = sent};
        }
        // The provider puts out anything it still owed the peer before taking more plaintext; that pass consumes
        // nothing and is followed by one that does.
        if (pass.consumed == 0 && pass.produced == 0) {
            return Transfer{.status = sent > 0 ? Status::Ok : Status::Other, .bytes = sent};
        }

        const Status pushed = flush(state);
        if (pushed == Status::Closed) return Transfer{.status = Status::Closed, .bytes = sent};
        if (pushed != Status::Ok) {
            // This chunk is encrypted but not yet gone, so it is owed rather than sent.
            state.owed = pass.consumed;
            return Transfer{.status = sent > 0 ? Status::Ok : Status::WouldBlock, .bytes = sent};
        }
        sent += pass.consumed;
    }
    return Transfer{.status = Status::Ok, .bytes = sent};
}

Transfer TlsStream::receive(std::span<std::byte> into) {
    if (state_ == nullptr) return Transfer{.status = Status::Closed, .bytes = 0};
    if (!state_->settled) return Transfer{.status = Status::WouldBlock, .bytes = 0};
    State& state = *state_;

    JNIEnv* const env  = jni::environment();
    const Java*   java = classes(env);

    for (;;) {
        if (!state.plain.empty()) {
            const std::size_t moved = std::min(into.size(), state.plain.size());
            std::memcpy(into.data(), state.plain.data(), moved);
            state.plain.erase(state.plain.begin(), state.plain.begin() + static_cast<std::ptrdiff_t>(moved));
            return Transfer{.status = Status::Ok, .bytes = moved};
        }
        if (state.closed && state.inbound.empty()) return Transfer{.status = Status::Closed, .bytes = 0};
        if (java == nullptr) return Transfer{.status = Status::Other, .bytes = 0};

        if (!state.inbound.empty()) {
            const Pass pass = run(env, *java, state, false, state.inbound, state.plain);
            if (pass.failure != Status::Ok) return Transfer{.status = Status::Other, .bytes = 0};
            state.inbound.erase(state.inbound.begin(),
                                state.inbound.begin() +
                                    static_cast<std::ptrdiff_t>(std::min(pass.consumed, state.inbound.size())));
            if (pass.outcome == Outcome::Closed) {
                // The peer said it is done. Anything already decrypted is still owed to the caller, which the top
                // of this loop hands over before reporting the close.
                state.closed = true;
                state.inbound.clear();
                continue;
            }
            if (pass.consumed > 0 || pass.produced > 0) continue;
        }

        // A carrier that has ended leaves an incomplete record incomplete for good.
        if (state.closed) {
            endOfStream(env, *java, state);
            state.inbound.clear();
            return Transfer{.status = Status::Closed, .bytes = 0};
        }

        // The provider wants bytes it has not been given. Take whatever the carrier has; if it has none, say so
        // rather than wait — a caller that wants to wait says so with waitReadable.
        const Transfer got = fill(state);
        if (got.bytes > 0) continue;
        if (got.status == Status::Closed) {
            endOfStream(env, *java, state);
            state.inbound.clear();
            return Transfer{.status = Status::Closed, .bytes = 0};
        }
        if (got.status == Status::Ok || got.status == Status::WouldBlock) {
            return Transfer{.status = Status::WouldBlock, .bytes = 0};
        }
        return Transfer{.status = got.status, .bytes = 0};
    }
}

Status TlsStream::waitReadable(std::chrono::milliseconds timeout) {
    if (state_ == nullptr) return Status::Closed;
    return state_->owned->waitReadable(timeout);
}

bool TlsStream::closed() const noexcept { return state_ == nullptr || state_->closed || state_->owned->closed(); }

Status certificateExpiry(std::span<const std::byte> der, std::int64_t& unixSeconds) {
    JNIEnv* const env  = jni::environment();
    const Java*   java = classes(env);
    if (java == nullptr) return Status::Other;
    jni::LocalFrame frame(env);

    const jobject certificate = certificateFrom(env, *java, der);
    if (certificate == nullptr || !env->IsInstanceOf(certificate, java->x509Certificate)) return Status::Other;
    const jobject notAfter = env->CallObjectMethod(certificate, java->x509GetNotAfter);
    if (thrown(env, *java) != Status::Ok || notAfter == nullptr) return Status::Other;
    const jlong milliseconds = env->CallLongMethod(notAfter, java->dateGetTime);
    if (thrown(env, *java) != Status::Ok) return Status::Other;

    // Date counts milliseconds from the Unix epoch; the caller wants whole seconds.
    unixSeconds = static_cast<std::int64_t>(milliseconds / 1000);
    return Status::Ok;
}

}  // namespace retropp::net

#endif  // __ANDROID__

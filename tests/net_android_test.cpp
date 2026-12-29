// What the transport does on Android that its surface does not show: a server's identity leaves nothing in the
// device's key store, and a bound datagram socket holds the Wi-Fi multicast lock until the last one closes. Both
// read Android's own objects through JNI, so on every other platform they skip, saying why.

#include <gtest/gtest.h>

#if defined(__ANDROID__)
#include "net_tls_harness.h"
#include "retropp/net.h"
#include "src/net/android_jni.h"
#include "src/net/wifi_multicast_lock.h"

#include <memory>
#include <optional>
#include <utility>
#endif

namespace {

[[maybe_unused]] constexpr const char* kAndroidAlone =
    "The device's key store and its Wi-Fi lock exist on Android alone.";

#if defined(__ANDROID__)

namespace jni = retropp::net::jni;
namespace net = retropp::net;

using net_tls_harness::bringUp;
using net_tls_harness::driveHandshake;
using net_tls_harness::Ends;
using net_tls_harness::inProcessPair;

// How many entries this app has in the device's key store, counted through KeyStore.aliases(). -1 when the store
// cannot be read.
int deviceKeyStoreEntries() {
    JNIEnv* const env = jni::environment();
    if (env == nullptr) return -1;
    jni::LocalFrame frame(env);

    const jclass keyStore = env->FindClass("java/security/KeyStore");
    if (jni::takeException(env) != nullptr || keyStore == nullptr) return -1;
    const jmethodID getInstance =
        env->GetStaticMethodID(keyStore, "getInstance", "(Ljava/lang/String;)Ljava/security/KeyStore;");
    const jmethodID load    = env->GetMethodID(keyStore, "load", "(Ljava/security/KeyStore$LoadStoreParameter;)V");
    const jmethodID aliases = env->GetMethodID(keyStore, "aliases", "()Ljava/util/Enumeration;");
    if (jni::takeException(env) != nullptr || getInstance == nullptr || load == nullptr || aliases == nullptr) {
        return -1;
    }

    const jstring name  = jni::toJava(env, "AndroidKeyStore");
    const jobject store = env->CallStaticObjectMethod(keyStore, getInstance, name);
    if (jni::takeException(env) != nullptr || store == nullptr) return -1;
    env->CallVoidMethod(store, load, nullptr);
    if (jni::takeException(env) != nullptr) return -1;
    const jobject each = env->CallObjectMethod(store, aliases);
    if (jni::takeException(env) != nullptr || each == nullptr) return -1;

    const jclass    enumeration     = env->GetObjectClass(each);
    const jmethodID hasMoreElements = env->GetMethodID(enumeration, "hasMoreElements", "()Z");
    const jmethodID nextElement     = env->GetMethodID(enumeration, "nextElement", "()Ljava/lang/Object;");
    if (jni::takeException(env) != nullptr || hasMoreElements == nullptr || nextElement == nullptr) return -1;

    int count = 0;
    for (;;) {
        const jboolean more = env->CallBooleanMethod(each, hasMoreElements);
        if (jni::takeException(env) != nullptr) return -1;
        if (!more) break;
        const jobject alias = env->CallObjectMethod(each, nextElement);
        if (jni::takeException(env) != nullptr) return -1;
        env->DeleteLocalRef(alias);
        ++count;
    }
    return count;
}

#endif  // __ANDROID__

TEST(NetAndroid, AServerIdentityLeavesNothingInTheDeviceKeyStore) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kAndroidAlone;
#else
    const int before = deviceKeyStoreEntries();
    ASSERT_GE(before, 0) << "the device's key store could not be read";

    std::unique_ptr<net::Stream> clientCarrier;
    std::unique_ptr<net::Stream> serverCarrier;
    ASSERT_TRUE(inProcessPair("android key store", clientCarrier, serverCarrier));

    // A server presents its identity through a whole handshake; the client accepts it on its pin.
    Ends ends;
    ASSERT_TRUE(bringUp(std::move(clientCarrier), std::move(serverCarrier), "loopback.p12", ends));
    ASSERT_EQ(driveHandshake(ends.client, ends.server), net::Status::Ok);

    EXPECT_EQ(deviceKeyStoreEntries(), before) << "presenting a server identity wrote to the device's key store";
#endif
}

TEST(NetAndroid, ABoundDatagramSocketHoldsTheWifiMulticastLockUntilItsLastClose) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kAndroidAlone;
#else
    using net::detail::wifiMulticastHeld;
    ASSERT_FALSE(wifiMulticastHeld()) << "a datagram socket from an earlier case is still bound";

    std::optional<net::DatagramSocket> first;
    {
        net::Bound bound = net::bindDatagram({.port = 0});
        ASSERT_EQ(bound.status, net::Status::Ok);
        EXPECT_TRUE(wifiMulticastHeld()) << "one bound socket does not hold the lock";
        first.emplace(std::move(bound.socket));
    }  // bound.socket, moved from, goes here
    EXPECT_TRUE(wifiMulticastHeld()) << "a moved-from socket going away released the lock";

    {
        net::Bound second = net::bindDatagram({.port = 0});
        ASSERT_EQ(second.status, net::Status::Ok);
        first.reset();
        EXPECT_TRUE(wifiMulticastHeld()) << "the first socket closing released the lock the second still holds";
    }  // the last socket closes here
    EXPECT_FALSE(wifiMulticastHeld()) << "the last socket closed and the lock is still held";
#endif
}

}  // namespace

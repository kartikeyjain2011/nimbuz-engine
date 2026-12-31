/*
 * NimbusStream SDK — JNI Bridge (Android)
 * AMD ref: sdk/util/jni/ (Java ↔ C++ bridge)
 * Namespace: nsdk::util
 *
 * Helper for managing JNI environment, thread attachment, and
 * exception handling when calling between Java and native C++
 * on Android.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef __ANDROID__

#include <jni.h>
#include <string>
#include <mutex>
#include <memory>

namespace nsdk::util
{
    class JNIBridge
    {
    public:
        typedef std::shared_ptr<JNIBridge> Ptr;

        /// Initialize with the JavaVM pointer (call from JNI_OnLoad).
        static bool Init(JavaVM* vm);

        /// Get the singleton instance.
        static JNIBridge& Instance();

        /// Get the JavaVM pointer.
        JavaVM* GetJavaVM() const { return m_VM; }

        /// Get JNIEnv for the current thread (attaches if needed).
        JNIEnv* GetEnv();

        /// Attach the current thread to the JVM.
        JNIEnv* AttachCurrentThread();

        /// Detach the current thread from the JVM.
        void DetachCurrentThread();

        /// Check and clear any pending Java exception.
        /// Returns true if an exception was pending.
        bool CheckException(JNIEnv* env);

        /// Convert a Java string to std::string.
        static std::string JavaStringToStd(JNIEnv* env, jstring jstr);

        /// Convert a std::string to Java string.
        static jstring StdStringToJava(JNIEnv* env, const std::string& str);

        /// Find a Java class by name (e.g., "com/nimbusplay/sdk/NimbusClient").
        jclass FindClass(const std::string& className);

        /// Get a method ID for an instance method.
        jmethodID GetMethodID(jclass clazz, const std::string& name, const std::string& sig);

        /// Get a method ID for a static method.
        jmethodID GetStaticMethodID(jclass clazz, const std::string& name, const std::string& sig);

    private:
        JNIBridge() = default;
        ~JNIBridge() = default;

        JNIBridge(const JNIBridge&) = delete;
        JNIBridge& operator=(const JNIBridge&) = delete;

        JavaVM*     m_VM = nullptr;
        std::recursive_mutex  m_Guard;
    };

    /// RAII helper for thread attachment.
    class JNIThreadScope
    {
    public:
        JNIThreadScope();
        ~JNIThreadScope();

        JNIEnv* GetEnv() const { return m_Env; }
        bool IsAttached() const { return m_Attached; }

    private:
        JNIEnv* m_Env = nullptr;
        bool    m_Attached = false;
    };

} // namespace nsdk::util

#endif // __ANDROID__

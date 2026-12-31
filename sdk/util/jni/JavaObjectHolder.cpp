/*
 * NimbusStream SDK — Java Object RAII Holder (Implementation)
 * AMD ref: ssdk::util::JavaObjectHolder (sdk/util/jni/JavaObjectHolder.cpp)
 * Namespace: nsdk::util
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef __ANDROID__

#include "JavaObjectHolder.h"

#include <android/log.h>
#include <cstdarg>

namespace nsdk::util
{
    static constexpr const char* TRACE_SCOPE = "nsdk::JavaObjectHolder";

    // ── Exception ────────────────────────────────────────────────────────

    JavaObjectHolder::Exception::Exception(const std::string& message)
        : m_Message(message)
    {
    }

    // ── Constructors ─────────────────────────────────────────────────────

    JavaObjectHolder::JavaObjectHolder(JNIEnv* env) noexcept
        : m_Env(env)
    {
    }

    JavaObjectHolder::JavaObjectHolder(JNIEnv* env, jobject obj) noexcept
        : m_Env(env)
    {
        if (obj != nullptr && env != nullptr)
        {
            m_Object = env->NewGlobalRef(obj);
        }
    }

    JavaObjectHolder::JavaObjectHolder(const JavaObjectHolder& other) noexcept
        : m_Env(other.m_Env)
    {
        if (other.m_Object != nullptr && m_Env != nullptr)
        {
            m_Object = m_Env->NewGlobalRef(other.m_Object);
        }
    }

    JavaObjectHolder::JavaObjectHolder(JavaObjectHolder&& other) noexcept
        : m_Env(other.m_Env)
        , m_Object(other.m_Object)
    {
        other.m_Object = nullptr;
        other.m_Env = nullptr;
    }

    JavaObjectHolder::~JavaObjectHolder()
    {
        if (m_Object != nullptr && m_Env != nullptr)
        {
            m_Env->DeleteGlobalRef(m_Object);
        }
    }

    // ── Assignment ───────────────────────────────────────────────────────

    JavaObjectHolder& JavaObjectHolder::operator=(const JavaObjectHolder& other) noexcept
    {
        if (this == &other)
        {
            return *this;
        }

        // Clean up old object
        if (m_Object != nullptr && m_Env != nullptr)
        {
            m_Env->DeleteGlobalRef(m_Object);
            m_Object = nullptr;
        }

        // Update env
        m_Env = other.m_Env;

        // Copy new object (create new global ref)
        if (other.m_Object != nullptr && m_Env != nullptr)
        {
            m_Object = m_Env->NewGlobalRef(other.m_Object);
        }

        return *this;
    }

    JavaObjectHolder& JavaObjectHolder::operator=(JavaObjectHolder&& other) noexcept
    {
        if (m_Object != nullptr && m_Env != nullptr)
        {
            m_Env->DeleteGlobalRef(m_Object);
        }
        m_Env = other.m_Env;
        other.m_Env = nullptr;
        m_Object = other.m_Object;
        other.m_Object = nullptr;
        return *this;
    }

    JavaObjectHolder& JavaObjectHolder::operator=(jobject obj) noexcept
    {
        if (m_Env != nullptr && m_Object != obj)
        {
            if (m_Object != nullptr)
            {
                m_Env->DeleteGlobalRef(m_Object);
            }
            m_Object = (obj != nullptr) ? m_Env->NewGlobalRef(obj) : nullptr;
        }
        return *this;
    }

    // ── Comparison ───────────────────────────────────────────────────────

    bool JavaObjectHolder::operator==(const JavaObjectHolder& other) const noexcept
    {
        return m_Env == other.m_Env && m_Object == other.m_Object;
    }

    bool JavaObjectHolder::operator!=(const JavaObjectHolder& other) const noexcept
    {
        return !operator==(other);
    }

    bool JavaObjectHolder::operator==(jobject obj) const noexcept
    {
        return (m_Env != nullptr && m_Object == obj) || (m_Object == nullptr && obj == nullptr);
    }

    bool JavaObjectHolder::operator!=(jobject obj) const noexcept
    {
        return !operator==(obj);
    }

    // ── GetClassName ─────────────────────────────────────────────────────

    std::string JavaObjectHolder::GetClassName() const noexcept(false)
    {
        if (m_Env == nullptr || m_Object == nullptr)
        {
            throw Exception("Cannot get class name: env or object is null");
        }

        jclass classClass = m_Env->FindClass("java/lang/Class");
        jmethodID getNameMethod = m_Env->GetMethodID(classClass, "getName", "()Ljava/lang/String;");
        jclass objClass = m_Env->GetObjectClass(m_Object);
        jstring className = static_cast<jstring>(m_Env->CallObjectMethod(objClass, getNameMethod));

        const char* chars = m_Env->GetStringUTFChars(className, nullptr);
        std::string result(chars ? chars : "");
        m_Env->ReleaseStringUTFChars(className, chars);

        m_Env->DeleteLocalRef(className);
        m_Env->DeleteLocalRef(objClass);
        m_Env->DeleteLocalRef(classClass);

        return result;
    }

    // ── Method invocation ────────────────────────────────────────────────

    void JavaObjectHolder::CallVoidMethod(const char* name, const char* signature, ...) noexcept(false)
    {
        if (m_Env == nullptr)
        {
            throw Exception("JNI environment cannot be NULL");
        }
        if (m_Object == nullptr)
        {
            throw Exception("Object cannot be NULL");
        }

        // Attach current thread to JVM (RAII)
        JNIThreadScope threadScope;
        JNIEnv* env = threadScope.GetEnv();
        if (env == nullptr)
        {
            __android_log_print(ANDROID_LOG_ERROR, TRACE_SCOPE, "Failed to attach current thread to JVM");
            throw std::bad_function_call();
        }

        jclass objClass = env->GetObjectClass(m_Object);
        jmethodID method = env->GetMethodID(objClass, name, signature);

        if (method != nullptr)
        {
            va_list args;
            va_start(args, signature);
            env->CallVoidMethodV(m_Object, method, args);
            va_end(args);
        }
        else
        {
            env->DeleteLocalRef(objClass);
            std::string msg = "Invalid call to Java method ";
            msg += GetClassName() + ".";
            msg += name;
            __android_log_print(ANDROID_LOG_ERROR, TRACE_SCOPE, "%s", msg.c_str());
            throw std::bad_function_call();
        }

        env->DeleteLocalRef(objClass);
    }

    JavaObjectHolder JavaObjectHolder::CallObjectMethod(const char* name, const char* signature, ...) noexcept(false)
    {
        if (m_Env == nullptr)
        {
            throw Exception("JNI environment cannot be NULL");
        }
        if (m_Object == nullptr)
        {
            throw Exception("Object cannot be NULL");
        }

        // Attach current thread to JVM (RAII)
        JNIThreadScope threadScope;
        JNIEnv* env = threadScope.GetEnv();
        if (env == nullptr)
        {
            __android_log_print(ANDROID_LOG_ERROR, TRACE_SCOPE, "Failed to attach current thread to JVM");
            throw std::bad_function_call();
        }

        jobject ret = nullptr;
        jclass objClass = env->GetObjectClass(m_Object);
        jmethodID method = env->GetMethodID(objClass, name, signature);

        if (method != nullptr)
        {
            va_list args;
            va_start(args, signature);
            ret = env->CallObjectMethodV(m_Object, method, args);
            va_end(args);
        }
        else
        {
            env->DeleteLocalRef(objClass);
            std::string msg = "Invalid call to Java method ";
            msg += GetClassName() + ".";
            msg += name;
            __android_log_print(ANDROID_LOG_ERROR, TRACE_SCOPE, "%s", msg.c_str());
            throw std::bad_function_call();
        }

        env->DeleteLocalRef(objClass);

        // Wrap the returned local ref in a holder (creates global ref)
        JavaObjectHolder holder(m_Env, ret);
        if (ret != nullptr)
        {
            env->DeleteLocalRef(ret);
        }
        return holder;
    }

} // namespace nsdk::util

#endif // __ANDROID__

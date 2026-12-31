/*
 * NimbusStream SDK — Java Object RAII Holder (Android)
 * AMD ref: ssdk::util::JavaObjectHolder (sdk/util/jni/JavaObjectHolder.h)
 * Namespace: nsdk::util
 *
 * RAII wrapper for Java jobject global references. Manages
 * NewGlobalRef/DeleteGlobalRef lifecycle. Supports copy (creates
 * new global ref), move, assignment from jobject. Has CallVoidMethod
 * and CallObjectMethod with variadic args for invoking Java methods.
 * Has GetClassName(). Exception class for error reporting.
 *
 * AMD mapping:
 *   ssdk::util::JavaENV → nsdk::util::JNIBridge (our JNI helper)
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef __ANDROID__

#include "JNIBridge.h"

#include <jni.h>
#include <memory>
#include <functional>
#include <string>
#include <stdexcept>

namespace nsdk::util
{
    class JavaObjectHolder
    {
    public:
        typedef std::shared_ptr<JavaObjectHolder> Ptr;

        /// Exception class for JNI error reporting.
        class Exception : public std::exception
        {
        public:
            explicit Exception(const std::string& message);

            const char* what() const noexcept override { return m_Message.c_str(); }

        private:
            std::string m_Message;
        };

    public:
        JavaObjectHolder() = default;
        explicit JavaObjectHolder(JNIEnv* env) noexcept;
        JavaObjectHolder(JNIEnv* env, jobject obj) noexcept;
        JavaObjectHolder(const JavaObjectHolder& other) noexcept;
        JavaObjectHolder(JavaObjectHolder&& other) noexcept;
        ~JavaObjectHolder();

        JavaObjectHolder& operator=(const JavaObjectHolder& other) noexcept;
        JavaObjectHolder& operator=(JavaObjectHolder&& other) noexcept;
        JavaObjectHolder& operator=(jobject obj) noexcept;

        bool operator==(const JavaObjectHolder& other) const noexcept;
        bool operator!=(const JavaObjectHolder& other) const noexcept;
        bool operator==(jobject obj) const noexcept;
        bool operator!=(jobject obj) const noexcept;

        inline operator jobject() const noexcept { return m_Object; }

        /// Get the Java class name of the held object.
        std::string GetClassName() const noexcept(false);

        /// Call a void method on the held object.
        void CallVoidMethod(const char* name, const char* signature, ...) noexcept(false);

        /// Call a method that returns a jobject on the held object.
        JavaObjectHolder CallObjectMethod(const char* name, const char* signature, ...) noexcept(false);

        /// Check if the holder is empty (no object held).
        inline bool IsEmpty() const noexcept { return m_Object == nullptr; }

    private:
        JNIEnv*     m_Env    = nullptr;
        jobject     m_Object = nullptr;
    };

} // namespace nsdk::util

#endif // __ANDROID__

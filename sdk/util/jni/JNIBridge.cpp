/*
 * NimbusStream SDK — JNI Bridge (Implementation)
 * Namespace: nsdk::util
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef __ANDROID__

#include "JNIBridge.h"

namespace nsdk::util
{
    bool JNIBridge::Init(JavaVM* vm)
    {
        auto& inst = Instance();
        std::lock_guard<std::recursive_mutex> lock(inst.m_Guard);
        inst.m_VM = vm;
        return (vm != nullptr);
    }

    JNIBridge& JNIBridge::Instance()
    {
        static JNIBridge instance;
        return instance;
    }

    JNIEnv* JNIBridge::GetEnv()
    {
        if (!m_VM) return nullptr;

        JNIEnv* env = nullptr;
        jint result = m_VM->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);

        if (result == JNI_EDETACHED)
        {
            return AttachCurrentThread();
        }

        return env;
    }

    JNIEnv* JNIBridge::AttachCurrentThread()
    {
        if (!m_VM) return nullptr;

        JNIEnv* env = nullptr;
        JavaVMAttachArgs args;
        args.version = JNI_VERSION_1_6;
        args.name = "NimbusStreamWorker";
        args.group = nullptr;

        jint result = m_VM->AttachCurrentThread(&env, &args);
        return (result == JNI_OK) ? env : nullptr;
    }

    void JNIBridge::DetachCurrentThread()
    {
        if (m_VM)
        {
            m_VM->DetachCurrentThread();
        }
    }

    bool JNIBridge::CheckException(JNIEnv* env)
    {
        if (!env) return false;

        if (env->ExceptionCheck())
        {
            env->ExceptionDescribe();
            env->ExceptionClear();
            return true;
        }
        return false;
    }

    std::string JNIBridge::JavaStringToStd(JNIEnv* env, jstring jstr)
    {
        if (!env || !jstr) return "";

        const char* chars = env->GetStringUTFChars(jstr, nullptr);
        if (!chars) return "";

        std::string result(chars);
        env->ReleaseStringUTFChars(jstr, chars);
        return result;
    }

    jstring JNIBridge::StdStringToJava(JNIEnv* env, const std::string& str)
    {
        if (!env) return nullptr;
        return env->NewStringUTF(str.c_str());
    }

    jclass JNIBridge::FindClass(const std::string& className)
    {
        JNIEnv* env = GetEnv();
        if (!env) return nullptr;

        jclass clazz = env->FindClass(className.c_str());
        CheckException(env);
        return clazz;
    }

    jmethodID JNIBridge::GetMethodID(jclass clazz, const std::string& name, const std::string& sig)
    {
        JNIEnv* env = GetEnv();
        if (!env || !clazz) return nullptr;

        jmethodID method = env->GetMethodID(clazz, name.c_str(), sig.c_str());
        CheckException(env);
        return method;
    }

    jmethodID JNIBridge::GetStaticMethodID(jclass clazz, const std::string& name, const std::string& sig)
    {
        JNIEnv* env = GetEnv();
        if (!env || !clazz) return nullptr;

        jmethodID method = env->GetStaticMethodID(clazz, name.c_str(), sig.c_str());
        CheckException(env);
        return method;
    }

    // ── JNIThreadScope ───────────────────────────────────────────────────

    JNIThreadScope::JNIThreadScope()
    {
        auto& bridge = JNIBridge::Instance();
        JavaVM* vm = bridge.GetJavaVM();
        if (!vm) return;

        JNIEnv* env = nullptr;
        jint result = vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);

        if (result == JNI_EDETACHED)
        {
            m_Env = bridge.AttachCurrentThread();
            m_Attached = (m_Env != nullptr);
        }
        else
        {
            m_Env = env;
            m_Attached = false; // Already attached, don't detach
        }
    }

    JNIThreadScope::~JNIThreadScope()
    {
        if (m_Attached)
        {
            JNIBridge::Instance().DetachCurrentThread();
        }
    }

} // namespace nsdk::util

#endif // __ANDROID__

/*
 * NimbusStream SDK — JNI Callback Dispatcher (Implementation)
 * Namespace: nsdk::util
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef __ANDROID__

#include "JNICallbackDispatcher.h"

namespace nsdk::util
{
    JNICallbackDispatcher::JNICallbackDispatcher() = default;

    JNICallbackDispatcher::~JNICallbackDispatcher()
    {
        UnregisterAll();
    }

    bool JNICallbackDispatcher::RegisterCallback(JNIEnv* env, EventType type,
                                                  jobject callback,
                                                  const std::string& methodName,
                                                  const std::string& methodSig)
    {
        if (!env || !callback) return false;

        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        int key = static_cast<int>(type);

        // Unregister existing callback for this type
        auto it = m_Callbacks.find(key);
        if (it != m_Callbacks.end())
        {
            if (it->second.globalRef)
            {
                env->DeleteGlobalRef(it->second.globalRef);
            }
            m_Callbacks.erase(it);
        }

        // Create global reference
        jobject globalRef = env->NewGlobalRef(callback);
        if (!globalRef) return false;

        // Get the method ID
        jclass clazz = env->GetObjectClass(globalRef);
        if (!clazz)
        {
            env->DeleteGlobalRef(globalRef);
            return false;
        }

        jmethodID methodId = env->GetMethodID(clazz, methodName.c_str(), methodSig.c_str());
        if (JNIBridge::Instance().CheckException(env) || !methodId)
        {
            env->DeleteGlobalRef(globalRef);
            return false;
        }

        CallbackInfo info;
        info.globalRef = globalRef;
        info.methodId = methodId;
        info.methodName = methodName;
        info.methodSig = methodSig;

        m_Callbacks[key] = info;
        return true;
    }

    void JNICallbackDispatcher::UnregisterCallback(EventType type)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        int key = static_cast<int>(type);
        auto it = m_Callbacks.find(key);
        if (it == m_Callbacks.end()) return;

        JNIEnv* env = JNIBridge::Instance().GetEnv();
        if (env && it->second.globalRef)
        {
            env->DeleteGlobalRef(it->second.globalRef);
        }

        m_Callbacks.erase(it);
    }

    void JNICallbackDispatcher::UnregisterAll()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        JNIEnv* env = JNIBridge::Instance().GetEnv();
        for (auto& [key, info] : m_Callbacks)
        {
            if (env && info.globalRef)
            {
                env->DeleteGlobalRef(info.globalRef);
            }
        }
        m_Callbacks.clear();
    }

    void JNICallbackDispatcher::DispatchInt(EventType type, int value)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        int key = static_cast<int>(type);
        auto it = m_Callbacks.find(key);
        if (it == m_Callbacks.end()) return;

        JNIThreadScope scope;
        JNIEnv* env = scope.GetEnv();
        if (!env) return;

        env->CallVoidMethod(it->second.globalRef, it->second.methodId, value);
        JNIBridge::Instance().CheckException(env);
    }

    void JNICallbackDispatcher::DispatchString(EventType type, const std::string& value)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        int key = static_cast<int>(type);
        auto it = m_Callbacks.find(key);
        if (it == m_Callbacks.end()) return;

        JNIThreadScope scope;
        JNIEnv* env = scope.GetEnv();
        if (!env) return;

        jstring jstr = JNIBridge::StdStringToJava(env, value);
        env->CallVoidMethod(it->second.globalRef, it->second.methodId, jstr);
        JNIBridge::Instance().CheckException(env);

        if (jstr) env->DeleteLocalRef(jstr);
    }

    void JNICallbackDispatcher::DispatchBytes(EventType type, const void* data, size_t size)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        int key = static_cast<int>(type);
        auto it = m_Callbacks.find(key);
        if (it == m_Callbacks.end()) return;

        JNIThreadScope scope;
        JNIEnv* env = scope.GetEnv();
        if (!env) return;

        jbyteArray jarray = env->NewByteArray(static_cast<jsize>(size));
        if (!jarray) return;

        env->SetByteArrayRegion(jarray, 0, static_cast<jsize>(size),
                                 static_cast<const jbyte*>(data));
        env->CallVoidMethod(it->second.globalRef, it->second.methodId, jarray);
        JNIBridge::Instance().CheckException(env);

        env->DeleteLocalRef(jarray);
    }

    bool JNICallbackDispatcher::HasCallback(EventType type) const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_Callbacks.count(static_cast<int>(type)) > 0;
    }

} // namespace nsdk::util

#endif // __ANDROID__

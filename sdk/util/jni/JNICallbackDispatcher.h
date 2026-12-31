/*
 * NimbusStream SDK — JNI Callback Dispatcher (Android)
 * AMD ref: sdk/util/jni/ (Java callback routing)
 * Namespace: nsdk::util
 *
 * Routes native C++ events to Java callback methods on Android.
 * Manages global references to Java callback objects and dispatches
 * events on the correct thread.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef __ANDROID__

#include "JNIBridge.h"

#include <string>
#include <mutex>
#include <memory>
#include <unordered_map>
#include <functional>

namespace nsdk::util
{
    class JNICallbackDispatcher
    {
    public:
        typedef std::shared_ptr<JNICallbackDispatcher> Ptr;

        /// Event types dispatched to Java.
        enum class EventType
        {
            SESSION_STARTED,
            SESSION_STOPPED,
            VIDEO_FRAME_DECODED,
            AUDIO_FRAME_DECODED,
            INPUT_EVENT,
            QUALITY_CHANGED,
            ERROR_OCCURRED,
            STATS_UPDATED
        };

        JNICallbackDispatcher();
        ~JNICallbackDispatcher();

        /// Register a Java callback object for a specific event type.
        /// Takes a global reference to the Java object.
        bool RegisterCallback(JNIEnv* env, EventType type, jobject callback,
                              const std::string& methodName, const std::string& methodSig);

        /// Unregister a callback for an event type.
        void UnregisterCallback(EventType type);

        /// Unregister all callbacks and release global references.
        void UnregisterAll();

        /// Dispatch an event with an integer value.
        void DispatchInt(EventType type, int value);

        /// Dispatch an event with a string value.
        void DispatchString(EventType type, const std::string& value);

        /// Dispatch an event with a byte array.
        void DispatchBytes(EventType type, const void* data, size_t size);

        /// Check if a callback is registered for an event type.
        bool HasCallback(EventType type) const;

    private:
        struct CallbackInfo
        {
            jobject     globalRef   = nullptr;
            jmethodID   methodId    = nullptr;
            std::string methodName;
            std::string methodSig;
        };

        std::unordered_map<int, CallbackInfo>   m_Callbacks;
        mutable std::recursive_mutex                      m_Guard;
    };

} // namespace nsdk::util

#endif // __ANDROID__

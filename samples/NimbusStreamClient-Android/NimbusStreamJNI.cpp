// MIT License
//
// Copyright (c) 2025 NimbusPlay. All rights reserved.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.

#include <jni.h>
#include <android/log.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>

#include <string>
#include <memory>
#include <mutex>

// TODO: Include nsdk headers when Android build is fully integrated
// #include "sdk/transports/transport-common/ClientTransport.h"
// #include "sdk/video/VideoDispatcher.h"
// #include "sdk/audio/AudioDispatcher.h"
// #include "sdk/controllers/client/ControllerManager.h"
// #include "sdk/util/jni/JNIBridge.h"

#define LOG_TAG "NimbusStreamJNI"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)
#define LOGD(...) __android_log_print(ANDROID_LOG_DEBUG, LOG_TAG, __VA_ARGS__)

namespace
{
    struct NimbusClientState
    {
        std::recursive_mutex              guard;
        bool                    initialized = false;
        bool                    connected = false;
        ANativeWindow*          nativeWindow = nullptr;
        int32_t                 surfaceWidth = 0;
        int32_t                 surfaceHeight = 0;

        // TODO: SDK objects
        // nsdk::transport_common::ClientTransport::Ptr    transport;
        // nsdk::video::VideoDispatcher::Ptr               videoDispatcher;
        // nsdk::audio::AudioDispatcher::Ptr               audioDispatcher;
        // nsdk::ctls::ControllerManager::Ptr              controllerManager;

        std::string             serverAddress;
        uint16_t                port = 1235;
        std::string             passphrase;
    };

    static std::unique_ptr<NimbusClientState> g_state;

} // anonymous namespace

extern "C"
{

// ============================================================================
// JNI native methods — called from NimbusActivity.java
// ============================================================================

JNIEXPORT jboolean JNICALL
Java_com_nimbusplay_stream_NimbusActivity_nativeInit(
    JNIEnv* env,
    jobject /*thiz*/,
    jstring serverAddress,
    jint port,
    jstring passphrase)
{
    LOGI("nativeInit: initializing NimbusStream client");

    g_state = std::make_unique<NimbusClientState>();
    std::lock_guard<std::recursive_mutex> lock(g_state->guard);

    // Extract Java strings
    if (serverAddress != nullptr)
    {
        const char* addr = env->GetStringUTFChars(serverAddress, nullptr);
        if (addr != nullptr)
        {
            g_state->serverAddress = addr;
            env->ReleaseStringUTFChars(serverAddress, addr);
        }
    }

    g_state->port = static_cast<uint16_t>(port);

    if (passphrase != nullptr)
    {
        const char* pass = env->GetStringUTFChars(passphrase, nullptr);
        if (pass != nullptr)
        {
            g_state->passphrase = pass;
            env->ReleaseStringUTFChars(passphrase, pass);
        }
    }

    // TODO: Initialize SDK components
    //
    // 1. Create transport client
    //    g_state->transport = nsdk::transport_common::ClientTransport::Ptr(
    //        new nsdk::transport_nimbus::ClientTransportImpl());
    //
    // 2. Create video dispatcher with MediaCodec decoder (Android hardware decode)
    //    - Use AMediaCodec API for NVDEC-equivalent hardware decode on mobile
    //    - Configure for H.264/HEVC based on server capabilities
    //
    // 3. Create audio dispatcher with AAudio output
    //    - AAudioStreamBuilder_setPerformanceMode(AAUDIO_PERFORMANCE_MODE_LOW_LATENCY)
    //
    // 4. Create controller manager for touch input
    //    g_state->controllerManager = nsdk::ctls::ControllerManager::Ptr(
    //        new nsdk::ctls::ControllerManager());

    g_state->initialized = true;
    LOGI("nativeInit: initialized (server=%s, port=%d, encrypted=%s)",
         g_state->serverAddress.c_str(), g_state->port,
         g_state->passphrase.empty() ? "no" : "yes");

    return JNI_TRUE;
}

JNIEXPORT jboolean JNICALL
Java_com_nimbusplay_stream_NimbusActivity_nativeConnect(
    JNIEnv* /*env*/,
    jobject /*thiz*/)
{
    if (g_state == nullptr || !g_state->initialized)
    {
        LOGE("nativeConnect: not initialized");
        return JNI_FALSE;
    }

    std::lock_guard<std::recursive_mutex> lock(g_state->guard);

    LOGI("nativeConnect: connecting to %s:%d",
         g_state->serverAddress.c_str(), g_state->port);

    // TODO: Connect to server
    //
    // 1. Start server discovery or direct connect:
    //    if (g_state->serverAddress.empty())
    //        g_state->transport->FindServers();
    //    else
    //        g_state->transport->Connect(g_state->serverAddress.c_str());
    //
    // 2. Subscribe to video and audio streams:
    //    g_state->transport->SubscribeToVideoStream();
    //    g_state->transport->SubscribeToAudioStream();
    //
    // 3. Start controller manager:
    //    g_state->controllerManager->Start();

    g_state->connected = true;
    LOGI("nativeConnect: connected (stub)");
    return JNI_TRUE;
}

JNIEXPORT void JNICALL
Java_com_nimbusplay_stream_NimbusActivity_nativeDisconnect(
    JNIEnv* /*env*/,
    jobject /*thiz*/)
{
    if (g_state == nullptr)
    {
        return;
    }

    std::lock_guard<std::recursive_mutex> lock(g_state->guard);

    LOGI("nativeDisconnect: disconnecting");

    // TODO: Disconnect and cleanup
    //
    // 1. Stop controller manager
    //    g_state->controllerManager->Stop();
    //
    // 2. Shutdown transport
    //    g_state->transport->Shutdown();
    //
    // 3. Release native window
    if (g_state->nativeWindow != nullptr)
    {
        ANativeWindow_release(g_state->nativeWindow);
        g_state->nativeWindow = nullptr;
    }

    g_state->connected = false;
    g_state->initialized = false;
    g_state.reset();

    LOGI("nativeDisconnect: disconnected");
}

JNIEXPORT void JNICALL
Java_com_nimbusplay_stream_NimbusActivity_nativeOnSurfaceCreated(
    JNIEnv* env,
    jobject /*thiz*/,
    jobject surface)
{
    if (g_state == nullptr)
    {
        LOGE("nativeOnSurfaceCreated: not initialized");
        return;
    }

    std::lock_guard<std::recursive_mutex> lock(g_state->guard);

    // Acquire native window from Java Surface
    ANativeWindow* window = ANativeWindow_fromSurface(env, surface);
    if (window == nullptr)
    {
        LOGE("nativeOnSurfaceCreated: failed to get native window from surface");
        return;
    }

    // Release previous window if any
    if (g_state->nativeWindow != nullptr)
    {
        ANativeWindow_release(g_state->nativeWindow);
    }

    g_state->nativeWindow = window;
    g_state->surfaceWidth = ANativeWindow_getWidth(window);
    g_state->surfaceHeight = ANativeWindow_getHeight(window);

    LOGI("nativeOnSurfaceCreated: surface %dx%d",
         g_state->surfaceWidth, g_state->surfaceHeight);

    // TODO: Initialize EGL/OpenGL ES rendering context
    //
    // 1. eglGetDisplay(EGL_DEFAULT_DISPLAY)
    // 2. eglInitialize(display, ...)
    // 3. eglChooseConfig(display, attribs, ...)
    // 4. eglCreateWindowSurface(display, config, window, ...)
    // 5. eglCreateContext(display, config, EGL_NO_CONTEXT, contextAttribs)
    // 6. eglMakeCurrent(display, surface, surface, context)
    //
    // Decoded video frames are rendered as GL textures to this surface.
}

JNIEXPORT void JNICALL
Java_com_nimbusplay_stream_NimbusActivity_nativeOnSurfaceChanged(
    JNIEnv* /*env*/,
    jobject /*thiz*/,
    jint width,
    jint height)
{
    if (g_state == nullptr)
    {
        return;
    }

    std::lock_guard<std::recursive_mutex> lock(g_state->guard);

    g_state->surfaceWidth = width;
    g_state->surfaceHeight = height;

    LOGI("nativeOnSurfaceChanged: %dx%d", width, height);

    // TODO: Update viewport and presentation resolution
    //   glViewport(0, 0, width, height);
    //   Notify video pipeline of resolution change for scaling
}

JNIEXPORT void JNICALL
Java_com_nimbusplay_stream_NimbusActivity_nativeOnTouchEvent(
    JNIEnv* /*env*/,
    jobject /*thiz*/,
    jint action,
    jint pointerId,
    jfloat x,
    jfloat y,
    jfloat pressure)
{
    if (g_state == nullptr || !g_state->connected)
    {
        return;
    }

    // TODO: Forward touch events to controller manager
    //
    // Map Android MotionEvent actions to nsdk touch events:
    //   ACTION_DOWN / ACTION_POINTER_DOWN → TouchBegin
    //   ACTION_MOVE                       → TouchUpdate
    //   ACTION_UP / ACTION_POINTER_UP     → TouchEnd
    //   ACTION_CANCEL                     → TouchCancel
    //
    // Normalize coordinates to [0.0, 1.0] range:
    //   float normX = x / g_state->surfaceWidth;
    //   float normY = y / g_state->surfaceHeight;
    //
    // g_state->controllerManager->OnTouchEvent(action, pointerId, normX, normY, pressure);

    LOGD("nativeOnTouchEvent: action=%d, pointer=%d, pos=(%.1f, %.1f), pressure=%.2f",
         action, pointerId, x, y, pressure);
}

} // extern "C"

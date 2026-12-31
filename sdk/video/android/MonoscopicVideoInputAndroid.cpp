/*
 * NimbusStream SDK — Android Monoscopic Video Input (Implementation)
 *
 * AMD ref: sdk/video/android/ (Android video input)
 * Namespace: nsdk::video
 *
 * Platform: Android (NDK)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "MonoscopicVideoInputAndroid.h"

namespace nsdk::video
{
    MonoscopicVideoInputAndroid::MonoscopicVideoInputAndroid(
        JNIEnv* env,
        Consumer& sink)
        : MonoscopicVideoInput(nullptr, sink) // No CUDA context on Android
        , m_JNIEnv(env)
    {
    }

    VideoDecodeEngine::Ptr MonoscopicVideoInputAndroid::CreateDecoder(
        const char* /*codec*/)
    {
        // On Android, we do not use NVDEC (VideoDecodeEngine).
        // Instead, the decode path is handled by MediaCodecDecoder which
        // is not a VideoDecodeEngine subclass — it uses the Android NDK
        // AMediaCodec API directly.
        //
        // The base class PumpFrames() loop calls SubmitInput/QueryOutput
        // on the VideoDecodeEngine. On Android, we return nullptr here
        // and the Android-specific pipeline (VideoReceiverAndroid) handles
        // decode via MediaCodecDecoder directly, bypassing the NVDEC path.
        //
        // This override exists to prevent the base class from attempting
        // to create an NVDEC decoder on Android where CUDA is unavailable.
        return nullptr;
    }

} // namespace nsdk::video

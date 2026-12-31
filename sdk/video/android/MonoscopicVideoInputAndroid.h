/*
 * NimbusStream SDK — Android Monoscopic Video Input
 *
 * AMD ref: sdk/video/android/ (Android video input)
 * Namespace: nsdk::video
 *
 * Android-specific video input: decode via MediaCodec + present to
 * Android Surface. Extends MonoscopicVideoInput to override the
 * decoder creation with MediaCodecDecoder instead of NVDEC.
 *
 * Platform: Android (NDK)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "../MonoscopicVideoInput.h"
#include "MediaCodecDecoder.h"

#include <jni.h>

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // MonoscopicVideoInputAndroid — Android decode + present
    //
    // Extends MonoscopicVideoInput to use MediaCodecDecoder instead of
    // NVDEC for hardware-accelerated decode on Android devices.
    //
    // The decoded frames are delivered to the Consumer interface
    // (same as the base class), but the decode path uses Android
    // MediaCodec instead of NVIDIA CUVID/NVDEC.
    //
    // Lifecycle:
    //   1. Construct with JNIEnv*, CUcontext (nullptr on Android), Consumer
    //   2. Init() — creates MediaCodecDecoder via overridden CreateDecoder
    //   3. SubmitInput() / PumpFrames() — inherited from base
    //   4. Terminate()
    // ─────────────────────────────────────────────────────────────────────────

    class MonoscopicVideoInputAndroid : public MonoscopicVideoInput
    {
    public:
        /// @param env   JNI environment pointer
        /// @param sink  Consumer that receives decoded frames
        MonoscopicVideoInputAndroid(JNIEnv* env, Consumer& sink);
        ~MonoscopicVideoInputAndroid() override = default;

        MonoscopicVideoInputAndroid(const MonoscopicVideoInputAndroid&) = delete;
        MonoscopicVideoInputAndroid& operator=(const MonoscopicVideoInputAndroid&) = delete;

    protected:
        /// Override to create MediaCodecDecoder instead of NVDEC decoder.
        VideoDecodeEngine::Ptr CreateDecoder(const char* codec) override;

    private:
        JNIEnv*     m_JNIEnv;
    };

} // namespace nsdk::video

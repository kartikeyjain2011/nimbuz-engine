/*
 * NimbusStream SDK — Android Video Receiver Pipeline
 *
 * AMD ref: sdk/video/android/VideoReceiver (Android)
 * AMD equivalent: ssdk::video::VideoReceiver (Android variant)
 * Namespace: nsdk::video
 *
 * Android-specific receiver pipeline: receives compressed video from
 * transport → decodes via MediaCodec → presents to Android SurfaceView.
 *
 * Extends VideoReceiverPipeline with Android-specific decode and
 * presentation logic using the NDK MediaCodec API.
 *
 * Platform: Android (NDK)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "../VideoReceiverPipeline.h"
#include "MediaCodecDecoder.h"

#include <jni.h>

#include <cstdint>
#include <memory>
#include <mutex>

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // VideoReceiverAndroid — Android decode + present pipeline
    //
    // AMD equivalent: ssdk::video::VideoReceiver (Android variant)
    //   - Extends VideoReceiverPipeline
    //   - Uses MediaCodecDecoder instead of NVDEC
    //   - Delivers decoded frames to Android SurfaceView
    //
    // Lifecycle:
    //   1. Construct with JNIEnv*
    //   2. Init(displayWidth, displayHeight)
    //   3. OnInputChanged() — creates MediaCodecDecoder
    //   4. SubmitInput() — forwards compressed data to decoder
    //   5. Terminate()
    // ─────────────────────────────────────────────────────────────────────────

    class VideoReceiverAndroid : public VideoReceiverPipeline
    {
    public:
        /// @param env  JNI environment pointer
        explicit VideoReceiverAndroid(JNIEnv* env);
        ~VideoReceiverAndroid() override;

        VideoReceiverAndroid(const VideoReceiverAndroid&) = delete;
        VideoReceiverAndroid& operator=(const VideoReceiverAndroid&) = delete;

        /// Initialize the Android receiver pipeline.
        /// @param displayWidth   Display surface width
        /// @param displayHeight  Display surface height
        bool Init(uint32_t displayWidth, uint32_t displayHeight);

        /// Stop the decoder and release resources.
        void Terminate();

        // ── VideoReceiverPipeline overrides ──────────────────────────────────

        /// Called when codec/resolution changes. Creates a new MediaCodecDecoder.
        bool OnInputChanged(
            const char* codec,
            transport_common::InitID initID,
            const NSize& resolution,
            const NRect& viewport,
            uint32_t bitDepth,
            bool stereoscopic,
            bool foveated,
            const void* initBlock,
            size_t initBlockSize) override;

        /// Forward compressed video data to MediaCodecDecoder.
        bool SubmitInput(
            const void* data,
            size_t size,
            transport_common::VideoFrame::SubframeType subframeType,
            bool discontinuity) override;

    private:
        /// Deliver a decoded frame to the Android SurfaceView.
        void OnVideoFrame(const std::vector<uint8_t>& frameData,
                          uint32_t width, uint32_t height, npts pts);

    private:
        JNIEnv*                             m_JNIEnv;
        std::unique_ptr<MediaCodecDecoder>  m_Decoder;

        uint32_t                            m_DisplayWidth      = 0;
        uint32_t                            m_DisplayHeight     = 0;
        bool                                m_PipelineInitialized = false;

        // Latest decoded frame for ANativeWindow rendering
        std::vector<uint8_t>                m_LastDecodedFrame;
        uint32_t                            m_LastDecodedWidth  = 0;
        uint32_t                            m_LastDecodedHeight = 0;
        npts                                m_LastDecodedPts    = 0;
        bool                                m_FrameAvailable    = false;
    };

} // namespace nsdk::video

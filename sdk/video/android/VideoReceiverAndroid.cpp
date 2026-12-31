/*
 * NimbusStream SDK — Android Video Receiver Pipeline (Implementation)
 *
 * AMD ref: sdk/video/android/VideoReceiver (Android)
 * AMD equivalent: ssdk::video::VideoReceiver (Android variant)
 * Namespace: nsdk::video
 *
 * Platform: Android (NDK)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "VideoReceiverAndroid.h"

namespace nsdk::video
{
    VideoReceiverAndroid::VideoReceiverAndroid(JNIEnv* env)
        : m_JNIEnv(env)
    {
    }

    VideoReceiverAndroid::~VideoReceiverAndroid()
    {
        Terminate();
    }

    bool VideoReceiverAndroid::Init(uint32_t displayWidth, uint32_t displayHeight)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_PipelineInitialized)
        {
            return false;
        }

        if (m_JNIEnv == nullptr || displayWidth == 0 || displayHeight == 0)
        {
            return false;
        }

        m_DisplayWidth  = displayWidth;
        m_DisplayHeight = displayHeight;
        m_PipelineInitialized = true;
        return true;
    }

    void VideoReceiverAndroid::Terminate()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (!m_PipelineInitialized)
        {
            return;
        }

        if (m_Decoder != nullptr)
        {
            m_Decoder->Terminate();
            m_Decoder.reset();
        }

        m_PipelineInitialized = false;
    }

    bool VideoReceiverAndroid::OnInputChanged(
        const char* codec,
        transport_common::InitID initID,
        const NSize& resolution,
        const NRect& viewport,
        uint32_t bitDepth,
        bool stereoscopic,
        bool foveated,
        const void* initBlock,
        size_t initBlockSize)
    {
        if (codec == nullptr || initBlock == nullptr || initBlockSize == 0)
        {
            return false;
        }

        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (!m_PipelineInitialized)
        {
            return false;
        }

        // Store base pipeline state
        VideoReceiverPipeline::OnInputChanged(
            codec, initID, resolution, viewport,
            bitDepth, stereoscopic, foveated,
            initBlock, initBlockSize);

        // Tear down existing decoder if present
        if (m_Decoder != nullptr)
        {
            m_Decoder->Terminate();
            m_Decoder.reset();
        }

        // Create a new MediaCodecDecoder for the given codec
        m_Decoder = std::make_unique<MediaCodecDecoder>(m_JNIEnv);

        if (!m_Decoder->Init(
                codec,
                static_cast<uint32_t>(resolution.width),
                static_cast<uint32_t>(resolution.height),
                initBlock,
                initBlockSize))
        {
            m_Decoder.reset();
            return false;
        }

        return true;
    }

    bool VideoReceiverAndroid::SubmitInput(
        const void* data,
        size_t size,
        transport_common::VideoFrame::SubframeType /*subframeType*/,
        bool /*discontinuity*/)
    {
        if (data == nullptr || size == 0)
        {
            return false;
        }

        if (m_Decoder == nullptr || !m_Decoder->IsInitialized())
        {
            return false;
        }

        // Submit compressed data to MediaCodec decoder
        if (!m_Decoder->SubmitInput(
                static_cast<const uint8_t*>(data),
                size,
                0)) // pts — extracted from bitstream
        {
            return false;
        }

        // Poll for decoded output and deliver to SurfaceView
        std::vector<uint8_t> frameData;
        uint32_t width = 0;
        uint32_t height = 0;
        npts pts = 0;

        while (m_Decoder->QueryOutput(frameData, width, height, pts))
        {
            OnVideoFrame(frameData, width, height, pts);
        }

        return true;
    }

    void VideoReceiverAndroid::OnVideoFrame(
        const std::vector<uint8_t>& frameData,
        uint32_t width,
        uint32_t height,
        npts pts)
    {
        // Deliver decoded NV12 frame to Android display surface.
        //
        // The preferred path is MediaCodec Surface output mode where
        // AMediaCodec_configure is called with an ANativeWindow and frames
        // render directly to the Surface without CPU copy. In that mode,
        // this callback would not receive raw frame data — instead,
        // AMediaCodec_releaseOutputBuffer(codec, idx, true) renders directly.
        //
        // For the CPU copy fallback path (when Surface output is not available),
        // we write the NV12 data to an ANativeWindow buffer:

        if (frameData.empty() || width == 0 || height == 0)
        {
            return;
        }

        // Store the latest decoded frame for the Android rendering layer.
        // The JNI bridge (NimbusJNI.cpp in samples/) polls this and
        // copies to the SurfaceView's ANativeWindow via:
        //   ANativeWindow_lock → memcpy NV12 → ANativeWindow_unlockAndPost
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            m_LastDecodedFrame = frameData;
            m_LastDecodedWidth = width;
            m_LastDecodedHeight = height;
            m_LastDecodedPts = pts;
            m_FrameAvailable = true;
        }
    }

} // namespace nsdk::video

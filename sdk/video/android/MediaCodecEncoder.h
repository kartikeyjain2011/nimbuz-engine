/*
 * NimbusStream SDK — Android MediaCodec Encoder
 *
 * AMD ref: sdk/video/android/ (Android encode path)
 * Namespace: nsdk::video
 *
 * Android hardware encoder for H.264/HEVC using the NDK MediaCodec API.
 * Used on Android clients that need to send video back to the server
 * (e.g., virtual webcam, AR feed).
 *
 * Uses AMediaCodec_* functions from <media/NdkMediaCodec.h>.
 *
 * Platform: Android (NDK)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "../Defines.h"

#include <jni.h>
#include <media/NdkMediaCodec.h>

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // MediaCodecEncoder — Android HW encoder via NDK AMediaCodec
    //
    // Wraps the Android MediaCodec encoder for H.264 or HEVC encoding.
    // Used on Android devices where NVENC is not available.
    //
    // Lifecycle:
    //   1. Construct with JNIEnv*
    //   2. Init(codec, width, height, bitrate, framerate)
    //   3. SubmitFrame() / GetEncodedFrame() loop
    //   4. Terminate()
    // ─────────────────────────────────────────────────────────────────────────

    class MediaCodecEncoder
    {
    public:
        /// @param env  JNI environment pointer for MediaCodec access
        explicit MediaCodecEncoder(JNIEnv* env);
        ~MediaCodecEncoder();

        MediaCodecEncoder(const MediaCodecEncoder&) = delete;
        MediaCodecEncoder& operator=(const MediaCodecEncoder&) = delete;

        /// Initialize the MediaCodec encoder.
        /// @param codec      Codec string ("avc" or "hevc")
        /// @param width      Frame width
        /// @param height     Frame height
        /// @param bitrate    Target bitrate in bits per second
        /// @param framerate  Target frame rate
        bool Init(const char* codec, uint32_t width, uint32_t height,
                  uint32_t bitrate, uint32_t framerate);

        /// Submit a raw frame for encoding.
        /// @param data  Raw YUV frame data (NV12 layout)
        /// @param size  Size of frame data in bytes
        /// @param pts   Presentation timestamp in microseconds
        bool SubmitFrame(const uint8_t* data, size_t size, npts pts);

        /// Retrieve the next encoded frame.
        /// @param output  Output: encoded bitstream data
        /// @param pts     Output: presentation timestamp
        /// @return true if a frame was retrieved
        bool GetEncodedFrame(std::vector<uint8_t>& output, npts& pts);

        /// Stop the encoder and release resources.
        void Terminate();

        inline bool IsInitialized() const noexcept { return m_Initialized; }

    private:
        /// Map codec string to Android MIME type.
        static const char* CodecToMimeType(const char* codec);

    private:
        JNIEnv*             m_JNIEnv        = nullptr;
        AMediaCodec*        m_Codec         = nullptr;
        std::string         m_MimeType;

        uint32_t            m_Width         = 0;
        uint32_t            m_Height        = 0;
        uint32_t            m_Bitrate       = 0;
        uint32_t            m_Framerate     = 0;

        bool                m_Initialized   = false;
        mutable std::recursive_mutex  m_Guard;
    };

} // namespace nsdk::video

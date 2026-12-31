/*
 * NimbusStream SDK — Android MediaCodec Decoder
 *
 * AMD ref: sdk/video/android/ (Android decode path)
 * Namespace: nsdk::video
 *
 * Android hardware decoder for H.264/HEVC/AV1 using the NDK MediaCodec API.
 * Used on Android clients to decode video received from the server.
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
    // MediaCodecDecoder — Android HW decoder via NDK AMediaCodec
    //
    // Wraps the Android MediaCodec decoder for H.264, HEVC, or AV1 decoding.
    // Used on Android devices where NVDEC is not available.
    //
    // Lifecycle:
    //   1. Construct with JNIEnv*
    //   2. Init(codec, width, height, initBlock, initSize)
    //   3. SubmitInput() / QueryOutput() loop
    //   4. Terminate()
    // ─────────────────────────────────────────────────────────────────────────

    class MediaCodecDecoder
    {
    public:
        /// @param env  JNI environment pointer for MediaCodec access
        explicit MediaCodecDecoder(JNIEnv* env);
        ~MediaCodecDecoder();

        MediaCodecDecoder(const MediaCodecDecoder&) = delete;
        MediaCodecDecoder& operator=(const MediaCodecDecoder&) = delete;

        /// Initialize the MediaCodec decoder.
        /// @param codec      Codec string ("avc", "hevc", "av1")
        /// @param width      Expected frame width
        /// @param height     Expected frame height
        /// @param initBlock  Codec-specific init data (SPS/PPS, VPS+SPS+PPS, SeqHdr)
        /// @param initSize   Size of init block in bytes
        bool Init(const char* codec, uint32_t width, uint32_t height,
                  const void* initBlock, size_t initSize);

        /// Submit compressed video data for decoding.
        /// @param data  Compressed NAL units / OBU data
        /// @param size  Size in bytes
        /// @param pts   Presentation timestamp in microseconds
        bool SubmitInput(const uint8_t* data, size_t size, npts pts);

        /// Retrieve the next decoded frame.
        /// @param output  Output: decoded frame data (NV12)
        /// @param width   Output: frame width
        /// @param height  Output: frame height
        /// @param pts     Output: presentation timestamp
        /// @return true if a frame was retrieved
        bool QueryOutput(std::vector<uint8_t>& output,
                         uint32_t& width, uint32_t& height, npts& pts);

        /// Stop the decoder and release resources.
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

        bool                m_Initialized   = false;
        mutable std::recursive_mutex  m_Guard;
    };

} // namespace nsdk::video

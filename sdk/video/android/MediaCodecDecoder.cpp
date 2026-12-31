/*
 * NimbusStream SDK — Android MediaCodec Decoder (Implementation)
 *
 * AMD ref: sdk/video/android/ (Android decode path)
 * Namespace: nsdk::video
 *
 * Platform: Android (NDK)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "MediaCodecDecoder.h"

#include <media/NdkMediaFormat.h>

#include <cstring>

namespace nsdk::video
{
    // Android MIME types for video codecs
    static constexpr const char* MIME_H264 = "video/avc";
    static constexpr const char* MIME_HEVC = "video/hevc";
    static constexpr const char* MIME_AV1  = "video/av01";

    // Timeout for dequeue operations (microseconds)
    static constexpr int64_t DEQUEUE_TIMEOUT_US = 10000; // 10ms

    // CSD-0 key for codec-specific data (SPS/PPS, VPS+SPS+PPS, SeqHdr)
    static constexpr const char* CSD_KEY = "csd-0";

    MediaCodecDecoder::MediaCodecDecoder(JNIEnv* env)
        : m_JNIEnv(env)
    {
    }

    MediaCodecDecoder::~MediaCodecDecoder()
    {
        Terminate();
    }

    bool MediaCodecDecoder::Init(
        const char* codec,
        uint32_t width,
        uint32_t height,
        const void* initBlock,
        size_t initSize)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_Initialized)
        {
            return false;
        }

        if (codec == nullptr || width == 0 || height == 0)
        {
            return false;
        }

        if (initBlock == nullptr || initSize == 0)
        {
            return false;
        }

        const char* mimeType = CodecToMimeType(codec);
        if (mimeType == nullptr)
        {
            return false;
        }

        m_MimeType  = mimeType;
        m_Width     = width;
        m_Height    = height;

        // Create decoder by MIME type
        m_Codec = AMediaCodec_createDecoderByType(mimeType);
        if (m_Codec == nullptr)
        {
            return false;
        }

        // Configure the decoder format with CSD-0 (codec-specific data)
        AMediaFormat* format = AMediaFormat_new();
        if (format == nullptr)
        {
            AMediaCodec_delete(m_Codec);
            m_Codec = nullptr;
            return false;
        }

        AMediaFormat_setString(format, AMEDIAFORMAT_KEY_MIME, mimeType);
        AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_WIDTH, static_cast<int32_t>(width));
        AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_HEIGHT, static_cast<int32_t>(height));

        // Set CSD-0 (codec-specific data: SPS/PPS for H.264, VPS+SPS+PPS for HEVC,
        // Sequence Header for AV1). This is required for the decoder to initialize
        // its internal state before receiving compressed frames.
        AMediaFormat_setBuffer(format, CSD_KEY, initBlock, initSize);

        media_status_t status = AMediaCodec_configure(m_Codec, format, nullptr, nullptr, 0);
        AMediaFormat_delete(format);

        if (status != AMEDIA_OK)
        {
            AMediaCodec_delete(m_Codec);
            m_Codec = nullptr;
            return false;
        }

        status = AMediaCodec_start(m_Codec);
        if (status != AMEDIA_OK)
        {
            AMediaCodec_delete(m_Codec);
            m_Codec = nullptr;
            return false;
        }

        m_Initialized = true;
        return true;
    }

    bool MediaCodecDecoder::SubmitInput(
        const uint8_t* data,
        size_t size,
        npts pts)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (!m_Initialized || m_Codec == nullptr || data == nullptr || size == 0)
        {
            return false;
        }

        // Dequeue an input buffer
        ssize_t bufIdx = AMediaCodec_dequeueInputBuffer(m_Codec, DEQUEUE_TIMEOUT_US);
        if (bufIdx < 0)
        {
            return false;
        }

        // Get the input buffer and copy compressed data
        size_t bufSize = 0;
        uint8_t* buf = AMediaCodec_getInputBuffer(m_Codec, static_cast<size_t>(bufIdx), &bufSize);
        if (buf == nullptr || bufSize < size)
        {
            return false;
        }

        std::memcpy(buf, data, size);

        // Queue the input buffer
        media_status_t status = AMediaCodec_queueInputBuffer(
            m_Codec,
            static_cast<size_t>(bufIdx),
            0,                          // offset
            size,                       // size
            static_cast<uint64_t>(pts), // presentationTimeUs
            0);                         // flags

        return (status == AMEDIA_OK);
    }

    bool MediaCodecDecoder::QueryOutput(
        std::vector<uint8_t>& output,
        uint32_t& width,
        uint32_t& height,
        npts& pts)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (!m_Initialized || m_Codec == nullptr)
        {
            return false;
        }

        AMediaCodecBufferInfo info = {};
        ssize_t bufIdx = AMediaCodec_dequeueOutputBuffer(m_Codec, &info, DEQUEUE_TIMEOUT_US);

        if (bufIdx == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED)
        {
            // Output format changed — update width/height from new format
            AMediaFormat* newFormat = AMediaCodec_getOutputFormat(m_Codec);
            if (newFormat != nullptr)
            {
                int32_t w = 0, h = 0;
                AMediaFormat_getInt32(newFormat, AMEDIAFORMAT_KEY_WIDTH, &w);
                AMediaFormat_getInt32(newFormat, AMEDIAFORMAT_KEY_HEIGHT, &h);
                if (w > 0) m_Width = static_cast<uint32_t>(w);
                if (h > 0) m_Height = static_cast<uint32_t>(h);
                AMediaFormat_delete(newFormat);
            }
            return false; // Retry on next call
        }

        if (bufIdx < 0)
        {
            return false;
        }

        // Get the output buffer and copy decoded frame data
        size_t bufSize = 0;
        uint8_t* buf = AMediaCodec_getOutputBuffer(m_Codec, static_cast<size_t>(bufIdx), &bufSize);
        if (buf == nullptr || info.size <= 0)
        {
            AMediaCodec_releaseOutputBuffer(m_Codec, static_cast<size_t>(bufIdx), false);
            return false;
        }

        output.resize(static_cast<size_t>(info.size));
        std::memcpy(output.data(), buf + info.offset, static_cast<size_t>(info.size));

        width  = m_Width;
        height = m_Height;
        pts    = static_cast<npts>(info.presentationTimeUs);

        AMediaCodec_releaseOutputBuffer(m_Codec, static_cast<size_t>(bufIdx), false);
        return true;
    }

    void MediaCodecDecoder::Terminate()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (!m_Initialized)
        {
            return;
        }

        if (m_Codec != nullptr)
        {
            AMediaCodec_stop(m_Codec);
            AMediaCodec_delete(m_Codec);
            m_Codec = nullptr;
        }

        m_Initialized = false;
    }

    const char* MediaCodecDecoder::CodecToMimeType(const char* codec)
    {
        if (codec == nullptr)
        {
            return nullptr;
        }

        if (std::strcmp(codec, CODEC_H264) == 0 || std::strcmp(codec, "avc") == 0)
        {
            return MIME_H264;
        }
        else if (std::strcmp(codec, CODEC_HEVC) == 0 || std::strcmp(codec, "hevc") == 0)
        {
            return MIME_HEVC;
        }
        else if (std::strcmp(codec, CODEC_AV1) == 0 || std::strcmp(codec, "av1") == 0)
        {
            return MIME_AV1;
        }

        return nullptr;
    }

} // namespace nsdk::video

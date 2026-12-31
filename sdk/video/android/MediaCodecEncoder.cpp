/*
 * NimbusStream SDK — Android MediaCodec Encoder (Implementation)
 *
 * AMD ref: sdk/video/android/ (Android encode path)
 * Namespace: nsdk::video
 *
 * Platform: Android (NDK)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "MediaCodecEncoder.h"

#include <media/NdkMediaFormat.h>

#include <cstring>

namespace nsdk::video
{
    // Android MIME types for video codecs
    static constexpr const char* MIME_H264 = "video/avc";
    static constexpr const char* MIME_HEVC = "video/hevc";

    // Timeout for dequeue operations (microseconds)
    static constexpr int64_t DEQUEUE_TIMEOUT_US = 10000; // 10ms

    MediaCodecEncoder::MediaCodecEncoder(JNIEnv* env)
        : m_JNIEnv(env)
    {
    }

    MediaCodecEncoder::~MediaCodecEncoder()
    {
        Terminate();
    }

    bool MediaCodecEncoder::Init(
        const char* codec,
        uint32_t width,
        uint32_t height,
        uint32_t bitrate,
        uint32_t framerate)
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

        const char* mimeType = CodecToMimeType(codec);
        if (mimeType == nullptr)
        {
            return false;
        }

        m_MimeType  = mimeType;
        m_Width     = width;
        m_Height    = height;
        m_Bitrate   = bitrate;
        m_Framerate = framerate;

        // Create encoder by MIME type
        m_Codec = AMediaCodec_createEncoderByType(mimeType);
        if (m_Codec == nullptr)
        {
            return false;
        }

        // Configure the encoder format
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
        AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_BIT_RATE, static_cast<int32_t>(bitrate));
        AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_FRAME_RATE, static_cast<int32_t>(framerate));
        AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_COLOR_FORMAT, 21); // COLOR_FormatYUV420SemiPlanar (NV12)
        AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_I_FRAME_INTERVAL, 0); // All-intra for cloud gaming

        media_status_t status = AMediaCodec_configure(m_Codec, format, nullptr, nullptr,
                                                       AMEDIACODEC_CONFIGURE_FLAG_ENCODE);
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

    bool MediaCodecEncoder::SubmitFrame(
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

        // Get the input buffer and copy frame data
        size_t bufSize = 0;
        uint8_t* buf = AMediaCodec_getInputBuffer(m_Codec, static_cast<size_t>(bufIdx), &bufSize);
        if (buf == nullptr || bufSize < size)
        {
            return false;
        }

        std::memcpy(buf, data, size);

        // Queue the input buffer with the presentation timestamp
        media_status_t status = AMediaCodec_queueInputBuffer(
            m_Codec,
            static_cast<size_t>(bufIdx),
            0,                          // offset
            size,                       // size
            static_cast<uint64_t>(pts), // presentationTimeUs
            0);                         // flags

        return (status == AMEDIA_OK);
    }

    bool MediaCodecEncoder::GetEncodedFrame(
        std::vector<uint8_t>& output,
        npts& pts)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (!m_Initialized || m_Codec == nullptr)
        {
            return false;
        }

        AMediaCodecBufferInfo info = {};
        ssize_t bufIdx = AMediaCodec_dequeueOutputBuffer(m_Codec, &info, DEQUEUE_TIMEOUT_US);

        if (bufIdx < 0)
        {
            return false;
        }

        // Get the output buffer and copy encoded data
        size_t bufSize = 0;
        uint8_t* buf = AMediaCodec_getOutputBuffer(m_Codec, static_cast<size_t>(bufIdx), &bufSize);
        if (buf == nullptr || info.size <= 0)
        {
            AMediaCodec_releaseOutputBuffer(m_Codec, static_cast<size_t>(bufIdx), false);
            return false;
        }

        output.resize(static_cast<size_t>(info.size));
        std::memcpy(output.data(), buf + info.offset, static_cast<size_t>(info.size));
        pts = static_cast<npts>(info.presentationTimeUs);

        AMediaCodec_releaseOutputBuffer(m_Codec, static_cast<size_t>(bufIdx), false);
        return true;
    }

    void MediaCodecEncoder::Terminate()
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

    const char* MediaCodecEncoder::CodecToMimeType(const char* codec)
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

        return nullptr;
    }

} // namespace nsdk::video

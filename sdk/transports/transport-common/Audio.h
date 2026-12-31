/*
 * NimbusStream SDK — Audio Buffer Types
 *
 * File #007
 * AMD reference: sdk/transports/transport-common/Audio.h
 * Namespace: nsdk::transport_common (AMD: ssdk::transport_common)
 *
 * AMD's Audio.h defines:
 *   - AudioBuffer (AMFBuffer wrapper, sequenceNumber, discontinuity, pts/duration)
 *   - TransmittableAudioBuffer (server-side, wraps encoded audio)
 *   - ReceivableAudioBuffer (client-side, wraps received audio)
 *   - AudioStreamDescriptor (codec, channels, layout, bitrate, samplingRate, format)
 *
 * NimbusStream changes:
 *   - amf::AMFBuffer → NBufferPtr (shared_ptr<NBuffer>, defined in Video.h)
 *   - amf::AMF_AUDIO_FORMAT → nsdk::NAudioFormat enum
 *   - amf::AMF_AUDIO_CHANNEL_LAYOUT → integer constants
 *   - amf_pts → nsdk::npts
 *   - AMF_RESULT → bool
 *   - Same class hierarchy, same method signatures, same member variables
 *
 * GPU: NVIDIA (NvFBC + NVENC + NVDEC + CUDA)
 * Transport: WebRTC (libwebrtc) + WebSocket + QUIC
 *
 * MIT License
 * Copyright (c) 2025 NimbusPlay. All rights reserved.
 */

#pragma once

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
#endif

#include "CodecDescriptor.h"
#include "Video.h"          // For NBufferPtr

#include <string>
#include <cstdint>

namespace nsdk
{
    // -------------------------------------------------------------------------
    // NAudioFormat — replaces amf::AMF_AUDIO_FORMAT
    //
    // AMD defines AMF_AUDIO_FORMAT in amf/public/include/core/AudioBuffer.h
    // with values like AMFAF_UNKNOWN, AMFAF_U8, AMFAF_S16, AMFAF_S32,
    // AMFAF_FLT, AMFAF_DBL, etc.
    //
    // We define our own equivalent enum with the same semantics.
    // -------------------------------------------------------------------------

    enum class NAudioFormat : int32_t
    {
        UNKNOWN     = -1,
        U8          = 0,    // Unsigned 8-bit
        S16         = 1,    // Signed 16-bit (most common for PCM)
        S32         = 2,    // Signed 32-bit
        FLT         = 3,    // 32-bit float
        DBL         = 4,    // 64-bit double
        U8P         = 5,    // Unsigned 8-bit planar
        S16P        = 6,    // Signed 16-bit planar
        S32P        = 7,    // Signed 32-bit planar
        FLTP        = 8,    // 32-bit float planar
        DBLP        = 9     // 64-bit double planar
    };

    // -------------------------------------------------------------------------
    // Audio channel layout constants — replaces amf::AMF_AUDIO_CHANNEL_LAYOUT
    //
    // AMD defines these as an enum in amf/public/include/core/AudioBuffer.h.
    // We use constexpr int32_t bitmask values matching the same semantics.
    // -------------------------------------------------------------------------

    namespace AudioChannelLayout
    {
        constexpr int32_t SPEAKER_FRONT_LEFT        = 0x1;
        constexpr int32_t SPEAKER_FRONT_RIGHT       = 0x2;
        constexpr int32_t SPEAKER_FRONT_CENTER      = 0x4;
        constexpr int32_t SPEAKER_LOW_FREQUENCY     = 0x8;
        constexpr int32_t SPEAKER_BACK_LEFT         = 0x10;
        constexpr int32_t SPEAKER_BACK_RIGHT        = 0x20;
        constexpr int32_t SPEAKER_SIDE_LEFT         = 0x200;
        constexpr int32_t SPEAKER_SIDE_RIGHT        = 0x400;

        constexpr int32_t LAYOUT_MONO               = SPEAKER_FRONT_CENTER;
        constexpr int32_t LAYOUT_STEREO             = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
        constexpr int32_t LAYOUT_SURROUND_51        = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT | SPEAKER_FRONT_CENTER |
                                                      SPEAKER_LOW_FREQUENCY | SPEAKER_BACK_LEFT | SPEAKER_BACK_RIGHT;
    }

} // namespace nsdk

namespace nsdk::transport_common
{
    // -------------------------------------------------------------------------
    // AudioBuffer — base class wrapping encoded/decoded audio data
    //
    // AMD: ssdk::transport_common::AudioBuffer
    //   - AMFBufferPtr m_Buf (ref-counted buffer)
    //   - GetBuffer(AMFBuffer**) with Acquire() ref counting
    //   - GetPts()/GetDuration() delegated to AMFBuffer
    //   - sequenceNumber, discontinuity flag
    //
    // We replace AMFBufferPtr with NBufferPtr. GetBuffer returns bool.
    // Pts/duration are read from the NBuffer's metadata fields.
    // -------------------------------------------------------------------------

    class AudioBuffer
    {
    protected:
        AudioBuffer() = default;
        AudioBuffer(const NBufferPtr& buffer, int64_t sequenceNumber, bool discontinuity = false);

    public:
        bool GetBuffer(NBufferPtr* buf);
        inline int64_t GetSequenceNumber() const noexcept { return m_SequenceNumber; }
        inline bool IsDiscontinuity() const noexcept { return m_Discontinuity; }

        npts GetPts() const noexcept;
        npts GetDuration() const noexcept;

    private:
        NBufferPtr      m_Buf;
        bool            m_Discontinuity     = false;
        int64_t         m_SequenceNumber    = 0;
    };

    // -------------------------------------------------------------------------
    // TransmittableAudioBuffer — server-side audio buffer
    //
    // AMD: ssdk::transport_common::TransmittableAudioBuffer
    //   - Inherits AudioBuffer
    //   - Constructor takes AMFBuffer* + sequenceNumber + discontinuity
    // -------------------------------------------------------------------------

    class TransmittableAudioBuffer : public AudioBuffer
    {
    public:
        TransmittableAudioBuffer(const NBufferPtr& buffer, int64_t sequenceNumber, bool discontinuity = false);
    };

    // -------------------------------------------------------------------------
    // ReceivableAudioBuffer — client-side audio buffer
    //
    // AMD: ssdk::transport_common::ReceivableAudioBuffer
    //   - Inherits AudioBuffer
    //   - Default ctor + parameterized ctor
    // -------------------------------------------------------------------------

    class ReceivableAudioBuffer : public AudioBuffer
    {
    public:
        ReceivableAudioBuffer() = default;
        ReceivableAudioBuffer(const NBufferPtr& buffer, int64_t sequenceNumber, bool discontinuity);
    };

    // -------------------------------------------------------------------------
    // AudioStreamDescriptor — describes an audio stream's properties
    //
    // AMD: ssdk::transport_common::AudioStreamDescriptor
    //   - description, codec, channels, layout, bitrate, bitsPerSample
    //   - AMF_AUDIO_FORMAT format, samplingRate, language
    //   - Auto-generates description string if nullptr passed
    //   - Default layout: FRONT_LEFT | FRONT_RIGHT (stereo)
    //
    // We replace AMF_AUDIO_FORMAT with NAudioFormat.
    // -------------------------------------------------------------------------

    class AudioStreamDescriptor
    {
    public:
        AudioStreamDescriptor() = default;
        AudioStreamDescriptor(const char* description, const char* codec, int32_t channels, int32_t layout, int32_t bitrate,
            int32_t bitsPerSample, NAudioFormat format, int32_t samplingRate, const char* language = nullptr);

        inline const std::string& GetDescription() const noexcept { return m_Description; }
        inline void SetDescription(const std::string& desc) noexcept { m_Description = desc; }

        inline uint32_t GetSourceID() const noexcept { return m_SourceID; }
        inline void SetSourceID(uint32_t id) noexcept { m_SourceID = id; }

        inline const std::string& GetCodec() const noexcept { return m_Codec; }
        inline void SetCodec(const std::string& codec) noexcept { m_Codec = codec; }

        inline const std::string& GetLanguage() const noexcept { return m_Language; }
        inline void SetLanguage(const std::string& language) noexcept { m_Language = language; }

        inline int32_t GetBitrate() const noexcept { return m_Bitrate; }
        inline void SetBitrate(int32_t rate) noexcept { m_Bitrate = rate; }

        inline int32_t GetNumOfChannels() const noexcept { return m_Channels; }
        inline void SetNumOfChannels(int32_t channels) noexcept { m_Channels = channels; }

        inline int32_t GetLayout() const noexcept { return m_Layout; }
        inline void SetLayout(int32_t layout) noexcept { m_Layout = layout; }

        inline int32_t GetSamplingRate() const noexcept { return m_SamplingRate; }
        inline void SetSamplingRate(int32_t rate) noexcept { m_SamplingRate = rate; }

        inline int32_t GetBitsPerSample() const noexcept { return m_BitsPerSample; }
        inline void SetBitsPerSample(int32_t bits) noexcept { m_BitsPerSample = bits; }

    protected:
        std::string         m_Description;
        uint32_t            m_SourceID          = 0;
        std::string         m_Codec;
        int32_t             m_Bitrate           = 0;
        int32_t             m_Channels          = 0;
        int32_t             m_Layout            = AudioChannelLayout::LAYOUT_STEREO;
        int32_t             m_SamplingRate      = 44100;
        int32_t             m_BitsPerSample     = 16;
        NAudioFormat        m_Format            = NAudioFormat::UNKNOWN;
        std::string         m_Language;
    };

} // namespace nsdk::transport_common

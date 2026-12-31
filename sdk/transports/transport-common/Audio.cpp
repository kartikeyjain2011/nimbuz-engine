/*
 * NimbusStream SDK — Audio Buffer Implementations
 *
 * File #008
 * AMD reference: sdk/transports/transport-common/Audio.cpp
 * Namespace: nsdk::transport_common (AMD: ssdk::transport_common)
 *
 * AMD's Audio.cpp implements:
 *   - AudioStreamDescriptor constructor with auto-description generation
 *     (mono/stereo 2.0/2.1/3.0/3.1/surround 5.0/5.1 based on channel layout)
 *   - AudioBuffer constructor (AMFBuffer*, sequenceNumber, discontinuity)
 *   - AudioBuffer::GetBuffer (AMFBuffer** with Acquire() ref counting)
 *   - AudioBuffer::GetPts / GetDuration (delegated to AMFBuffer)
 *   - TransmittableAudioBuffer constructor
 *   - ReceivableAudioBuffer constructor
 *
 * NimbusStream changes:
 *   - AMFBuffer → NBufferPtr (shared_ptr<NBuffer>, defined in Video.h)
 *   - amf::AMF_AUDIO_FORMAT → nsdk::NAudioFormat
 *   - amf::AMF_AUDIO_CHANNEL_LAYOUT → nsdk::AudioChannelLayout constants
 *   - AMF_RESULT → bool
 *   - amf_pts → npts
 *   - No AMF TraceAdapter — we use simple return codes
 *   - Same logic, same patterns, same member variables
 *
 * GPU: NVIDIA (NvFBC + NVENC + NVDEC + CUDA)
 * Transport: WebRTC (libwebrtc) + WebSocket + QUIC
 *
 * MIT License
 * Copyright (c) 2025 NimbusPlay. All rights reserved.
 */

#include "Audio.h"

#include <sstream>

namespace nsdk::transport_common
{
    // =========================================================================
    // AudioStreamDescriptor
    // =========================================================================

    AudioStreamDescriptor::AudioStreamDescriptor(const char* description, const char* codec, int32_t channels, int32_t layout, int32_t bitrate,
                                                 int32_t bitsPerSample, NAudioFormat format, int32_t samplingRate, const char* language) :
        m_Codec(codec),
        m_Bitrate(bitrate),
        m_Channels(channels),
        m_Layout(layout),
        m_SamplingRate(samplingRate),
        m_BitsPerSample(bitsPerSample),
        m_Format(format)
    {
        if (language != nullptr)
        {
            m_Language = language;
        }

        if (description != nullptr)
        {
            m_Description = description;
        }
        else
        {
            // Auto-generate description string from language, sample rate, bitrate,
            // and channel layout. AMD generates strings like:
            //   "44100Hz, 128kbps, stereo 2.0"
            //   "en, 48000Hz, 256kbps, surround 5.1"
            std::stringstream str;
            str << m_Language << (m_Language.length() > 0 ? ", " : "") << m_SamplingRate << "Hz, " << float(bitrate) / 1024 << "kbps, ";

            // AMD uses amf::AMFACL_SPEAKER_* constants for layout matching.
            // We use our nsdk::AudioChannelLayout equivalents with the same
            // bitmask values and the same switch-case structure.
            switch (layout)
            {
            case AudioChannelLayout::SPEAKER_FRONT_CENTER:
                str << "mono";
                break;
            case AudioChannelLayout::SPEAKER_FRONT_LEFT | AudioChannelLayout::SPEAKER_FRONT_RIGHT:
                str << "stereo 2.0";
                break;
            case AudioChannelLayout::SPEAKER_FRONT_LEFT | AudioChannelLayout::SPEAKER_FRONT_RIGHT | AudioChannelLayout::SPEAKER_LOW_FREQUENCY:
                str << "stereo 2.1";
                break;
            case AudioChannelLayout::SPEAKER_FRONT_RIGHT | AudioChannelLayout::SPEAKER_FRONT_CENTER | AudioChannelLayout::SPEAKER_FRONT_LEFT:
                str << "stereo 3.0";
                break;
            case AudioChannelLayout::SPEAKER_FRONT_RIGHT | AudioChannelLayout::SPEAKER_FRONT_CENTER | AudioChannelLayout::SPEAKER_FRONT_LEFT | AudioChannelLayout::SPEAKER_LOW_FREQUENCY:
                str << "stereo 3.1";
                break;
            case AudioChannelLayout::SPEAKER_FRONT_RIGHT | AudioChannelLayout::SPEAKER_FRONT_CENTER | AudioChannelLayout::SPEAKER_FRONT_LEFT | AudioChannelLayout::SPEAKER_BACK_LEFT | AudioChannelLayout::SPEAKER_BACK_RIGHT:
                str << "surround 5.0";
                break;
            case AudioChannelLayout::SPEAKER_FRONT_RIGHT | AudioChannelLayout::SPEAKER_FRONT_CENTER | AudioChannelLayout::SPEAKER_FRONT_LEFT | AudioChannelLayout::SPEAKER_BACK_LEFT | AudioChannelLayout::SPEAKER_BACK_RIGHT | AudioChannelLayout::SPEAKER_LOW_FREQUENCY:
                str << "surround 5.1";
                break;
            default:
                str << channels << "-ch surround";
                break;
            }
            m_Description = str.str();
        }
    }

    // =========================================================================
    // AudioBuffer
    // =========================================================================

    AudioBuffer::AudioBuffer(const NBufferPtr& buffer, int64_t sequenceNumber, bool discontinuity) :
        m_Buf(buffer),
        m_Discontinuity(discontinuity),
        m_SequenceNumber(sequenceNumber)
    {
    }

    bool AudioBuffer::GetBuffer(NBufferPtr* buf)
    {
        if (buf == nullptr)
        {
            return false;
        }

        // NBufferPtr is a shared_ptr — assignment increments the ref count
        // automatically, matching AMD's Acquire() semantics on AMFBuffer.
        *buf = m_Buf;
        return true;
    }

    npts AudioBuffer::GetPts() const noexcept
    {
        return m_Buf != nullptr ? m_Buf->GetPts() : -1;
    }

    npts AudioBuffer::GetDuration() const noexcept
    {
        return m_Buf != nullptr ? m_Buf->GetDuration() : -1;
    }

    // =========================================================================
    // TransmittableAudioBuffer
    // =========================================================================

    TransmittableAudioBuffer::TransmittableAudioBuffer(const NBufferPtr& buffer, int64_t sequenceNumber, bool discontinuity) :
        AudioBuffer(buffer, sequenceNumber, discontinuity)
    {
    }

    // =========================================================================
    // ReceivableAudioBuffer
    // =========================================================================

    ReceivableAudioBuffer::ReceivableAudioBuffer(const NBufferPtr& buffer, int64_t sequenceNumber, bool discontinuity) :
        AudioBuffer(buffer, sequenceNumber, discontinuity)
    {
    }

} // namespace nsdk::transport_common

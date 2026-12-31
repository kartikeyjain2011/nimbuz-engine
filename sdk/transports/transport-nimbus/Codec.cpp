/*
 * NimbusStream SDK — Codec Serialization Implementation
 * File #036b — Section 2: transport-nimbus
 * AMD ref: transport-amd/Codec.cpp (168 lines)
 * Namespace: nsdk::transport_nimbus
 *
 * Codec descriptor serialization: JSON encode/decode for video and audio
 * codec descriptors. Used during codec negotiation between client and server.
 * Video codecs carry resolution + framerate; audio codecs carry sample rate,
 * channels, and layout. Compatibility checks for SDP-style matching.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "Codec.h"

#include <algorithm>
#include <cctype>

namespace nsdk::transport_nimbus
{
    // ─────────────────────────────────────────────────────────────────────────
    // CodecSerializer — base class JSON helpers
    // ─────────────────────────────────────────────────────────────────────────

    static const char* CODEC_ID = "Codec";

    bool CodecSerializer::Compare(
        const nsdk::CodecDescriptor& first,
        const nsdk::CodecDescriptor& second) noexcept
    {
        // Case-insensitive name comparison
        return first.GetName().length() == second.GetName().length() &&
            std::equal(first.GetName().begin(), first.GetName().end(),
                       second.GetName().begin(),
                       [](char a, char b) {
                           return std::tolower(a) == std::tolower(b);
                       });
    }

    bool CodecSerializer::FromJSON(
        nsdk::CodecDescriptor& descriptor, const nlohmann::json& node)
    {
        if (node.contains(CODEC_ID))
        {
            descriptor.SetName(node[CODEC_ID].get<std::string>());
            return true;
        }
        return false;
    }

    nlohmann::json CodecSerializer::ToJSON(
        const nsdk::CodecDescriptor& descriptor)
    {
        nlohmann::json node;
        node[CODEC_ID] = descriptor.GetName();
        return node;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // VideoCodec — resolution + framerate
    // ─────────────────────────────────────────────────────────────────────────

    static const char* VIDEO_CODEC_RESOLUTION = "Resolution";
    static const char* VIDEO_CODEC_FRAMERATE  = "Framerate";

    VideoCodec::VideoCodec(
        const std::string& name, const NSize& resolution, const NRate& frameRate)
        : VideoCodecDescriptor(name, resolution, frameRate)
    {
    }

    bool VideoCodec::FromJSON(const nlohmann::json& node)
    {
        bool result = CodecSerializer::FromJSON(*this, node);
        if (result)
        {
            if (node.contains(VIDEO_CODEC_RESOLUTION))
            {
                auto& res = node[VIDEO_CODEC_RESOLUTION];
                if (res.contains("width"))
                    m_Resolution.width = res["width"].get<int32_t>();
                if (res.contains("height"))
                    m_Resolution.height = res["height"].get<int32_t>();
            }
            if (node.contains(VIDEO_CODEC_FRAMERATE))
            {
                auto& rate = node[VIDEO_CODEC_FRAMERATE];
                if (rate.contains("num"))
                    m_FrameRate.num = rate["num"].get<uint32_t>();
                if (rate.contains("den"))
                    m_FrameRate.den = rate["den"].get<uint32_t>();
            }
        }
        return result;
    }

    nlohmann::json VideoCodec::ToJSON() const
    {
        nlohmann::json node = CodecSerializer::ToJSON(*this);
        if (m_Resolution.width != 0 || m_Resolution.height != 0)
        {
            node[VIDEO_CODEC_RESOLUTION] = {
                {"width", m_Resolution.width},
                {"height", m_Resolution.height}
            };
        }
        if (m_FrameRate.num != 0)
        {
            node[VIDEO_CODEC_FRAMERATE] = {
                {"num", m_FrameRate.num},
                {"den", m_FrameRate.den}
            };
        }
        return node;
    }

    static bool AreResolutionsCompatible(const NSize& r1, const NSize& r2)
    {
        return (r1.width == 0 || r2.width == 0 || r1.width == r2.width) &&
               (r1.height == 0 || r2.height == 0 || r1.height == r2.height);
    }

    static bool AreFrameRatesCompatible(const NRate& r1, const NRate& r2)
    {
        return (r1.num == 0 || r2.num == 0 || r1.num == r2.num) &&
               (r1.den == 0 || r2.den == 0 || r1.den == r2.den);
    }

    bool VideoCodec::IsCompatibleWith(const VideoCodec& other) const noexcept
    {
        return Compare(*this, other) &&
               AreResolutionsCompatible(m_Resolution, other.GetResolution()) &&
               AreFrameRatesCompatible(m_FrameRate, other.GetFrameRate());
    }

    // ─────────────────────────────────────────────────────────────────────────
    // AudioCodec — sample rate + channels + layout
    // ─────────────────────────────────────────────────────────────────────────

    static const char* AUDIO_CODEC_SAMPLE_RATE = "SampleRate";
    static const char* AUDIO_CODEC_CHANNELS    = "Channels";
    static const char* AUDIO_CODEC_LAYOUT      = "Layout";

    AudioCodec::AudioCodec(
        const std::string& name, uint32_t samplingRate,
        uint32_t channels, uint32_t layout)
        : AudioCodecDescriptor(name, samplingRate, channels, layout)
    {
    }

    bool AudioCodec::FromJSON(const nlohmann::json& node)
    {
        bool result = CodecSerializer::FromJSON(*this, node);
        if (result)
        {
            if (node.contains(AUDIO_CODEC_SAMPLE_RATE))
                m_SamplingRate = node[AUDIO_CODEC_SAMPLE_RATE].get<uint32_t>();
            if (node.contains(AUDIO_CODEC_CHANNELS))
                m_Channels = node[AUDIO_CODEC_CHANNELS].get<uint32_t>();
            if (node.contains(AUDIO_CODEC_LAYOUT))
                m_Layout = node[AUDIO_CODEC_LAYOUT].get<uint32_t>();
        }
        return result;
    }

    nlohmann::json AudioCodec::ToJSON() const
    {
        nlohmann::json node = CodecSerializer::ToJSON(*this);
        if (m_SamplingRate != 0)
            node[AUDIO_CODEC_SAMPLE_RATE] = m_SamplingRate;
        if (m_Channels != 0)
            node[AUDIO_CODEC_CHANNELS] = m_Channels;
        if (m_Layout != 0)
            node[AUDIO_CODEC_LAYOUT] = m_Layout;
        return node;
    }

    bool AudioCodec::IsCompatibleWith(const AudioCodec& other) const noexcept
    {
        return Compare(*this, other) &&
               (m_SamplingRate == 0 || other.GetSamplingRate() == 0 ||
                m_SamplingRate == other.GetSamplingRate()) &&
               (m_Channels == 0 || other.GetChannels() == 0 ||
                m_Channels == other.GetChannels()) &&
               (m_Layout == 0 || other.GetLayout() == 0 ||
                m_Layout == other.GetLayout());
    }

} // namespace nsdk::transport_nimbus

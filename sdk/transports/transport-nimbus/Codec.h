/*
 * NimbusStream SDK — Codec Negotiation Helpers
 *
 * File #5 of 38 — Section 2: transport-nimbus
 * AMD reference: sdk/transports/transport-amd/Codec.h
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * AMD's Codec.h defines:
 *   - CodecSerializer: base class with Compare, FromJSON, ToJSON
 *   - VideoCodec: inherits VideoCodecDescriptor + CodecSerializer
 *     - operator==, operator!=, IsCompatibleWith
 *     - FromJSON/ToJSON for wire serialization
 *   - AudioCodec: inherits AudioCodecDescriptor + CodecSerializer
 *     - operator==, operator!=, IsCompatibleWith
 *     - FromJSON/ToJSON for wire serialization
 *
 * NimbusStream changes:
 *   - JSONParser → nlohmann::json (header-only, no AMF dependency)
 *   - NSize → NSize, NRate → NRate (from CodecDescriptor.h)
 *   - Same class hierarchy, same serialization interface
 *   - Added SDP profile-level-id support for WebRTC codec negotiation
 *
 * MIT License
 * Copyright (c) 2025 NimbusPlay. All rights reserved.
 */

#pragma once

#include "../transport-common/CodecDescriptor.h"

#include <nlohmann/json.hpp>
#include <string>

namespace nsdk::transport_nimbus
{
    // -------------------------------------------------------------------------
    // CodecSerializer — base class for codec JSON serialization
    // -------------------------------------------------------------------------

    class CodecSerializer
    {
    protected:
        CodecSerializer() = default;

        static bool Compare(const CodecDescriptor& first, const CodecDescriptor& second) noexcept;
        static bool FromJSON(CodecDescriptor& descriptor, const nlohmann::json& node);
        static nlohmann::json ToJSON(const CodecDescriptor& descriptor);
    };

    // -------------------------------------------------------------------------
    // VideoCodec — video codec descriptor with serialization
    // -------------------------------------------------------------------------

    class VideoCodec :
        public VideoCodecDescriptor,
        public CodecSerializer
    {
    public:
        VideoCodec() = default;
        VideoCodec(const std::string& name, const NSize& resolution, const NRate& frameRate);

        inline bool operator==(const VideoCodec& other) const noexcept
        {
            return m_Name == other.m_Name &&
                   m_FrameRate.num == other.m_FrameRate.num && m_FrameRate.den == other.m_FrameRate.den &&
                   m_Resolution.width == other.m_Resolution.width && m_Resolution.height == other.m_Resolution.height;
        }
        inline bool operator!=(const VideoCodec& other) const noexcept { return !operator==(other); }
        bool IsCompatibleWith(const VideoCodec& other) const noexcept;

        bool FromJSON(const nlohmann::json& node);
        nlohmann::json ToJSON() const;
    };

    // -------------------------------------------------------------------------
    // AudioCodec — audio codec descriptor with serialization
    // -------------------------------------------------------------------------

    class AudioCodec :
        public AudioCodecDescriptor,
        public CodecSerializer
    {
    public:
        AudioCodec() = default;
        AudioCodec(const std::string& name, uint32_t samplingRate, uint32_t channels, uint32_t layout);

        inline bool operator==(const AudioCodec& other) const noexcept
        {
            return m_Name == other.m_Name && m_SamplingRate == other.m_SamplingRate;
        }
        inline bool operator!=(const AudioCodec& other) const noexcept { return !operator==(other); }
        bool IsCompatibleWith(const AudioCodec& other) const noexcept;

        bool FromJSON(const nlohmann::json& node);
        nlohmann::json ToJSON() const;
    };

} // namespace nsdk::transport_nimbus

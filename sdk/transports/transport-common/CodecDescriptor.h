/*
 * NimbusStream SDK — Codec Capability Descriptor
 *
 * File #011
 * AMD reference: sdk/transports/transport-common/CodecDescriptor.h
 * Namespace: nsdk (AMD: ssdk)
 *
 * AMD's CodecDescriptor.h defines:
 *   - CodecDescriptor base class (name string, protected ctor)
 *   - VideoCodecDescriptor (name, resolution AMFSize, frameRate AMFRate)
 *   - AudioCodecDescriptor (name, samplingRate, channels, layout)
 *
 * NimbusStream changes:
 *   - Replaces AMFSize with NSize, AMFRate with NRate (our own types)
 *   - Adds NVIDIA-specific fields: profile, level, bitDepth, sdpProfileLevelId
 *   - Same class hierarchy: CodecDescriptor → VideoCodecDescriptor / AudioCodecDescriptor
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

#include <cstdint>
#include <string>

namespace nsdk
{
    // -------------------------------------------------------------------------
    // Platform types replacing AMD's AMFSize, AMFRate, AMFRect, AMFPoint, etc.
    //
    // AMD uses types from amf/public/include/core/Platform.h
    // We define our own minimal equivalents so we don't depend on AMF.
    // -------------------------------------------------------------------------

    struct NSize
    {
        int32_t     width   = 0;
        int32_t     height  = 0;
    };

    inline NSize NConstructSize(int32_t w, int32_t h) { return NSize{w, h}; }

    struct NRate
    {
        uint32_t    num     = 0;
        uint32_t    den     = 1;
    };

    inline NRate NConstructRate(uint32_t n, uint32_t d) { return NRate{n, d}; }

    struct NRect
    {
        int32_t     left    = 0;
        int32_t     top     = 0;
        int32_t     right   = 0;
        int32_t     bottom  = 0;
    };

    struct NPoint
    {
        int32_t     x       = 0;
        int32_t     y       = 0;
    };

    struct NFloatPoint3D
    {
        float       x       = 0.0f;
        float       y       = 0.0f;
        float       z       = 0.0f;
    };

    struct NFloatVector4D
    {
        float       x       = 0.0f;
        float       y       = 0.0f;
        float       z       = 0.0f;
        float       w       = 1.0f;
    };

    // Timestamp type (microseconds), replaces AMD's amf_pts
    typedef int64_t npts;

    // -------------------------------------------------------------------------
    // CodecDescriptor — base class for codec descriptors
    //
    // AMD: ssdk::CodecDescriptor
    //   - Protected ctor
    //   - m_Name (string)
    //   - GetName() / SetName()
    // -------------------------------------------------------------------------

    class CodecDescriptor
    {
    protected:
        CodecDescriptor() = default;
        CodecDescriptor(const std::string& name) : m_Name(name) {}

    public:
        virtual ~CodecDescriptor() = default;

        inline const std::string&   GetName() const noexcept    { return m_Name; }
        inline void                 SetName(const std::string& name) noexcept { m_Name = name; }

    protected:
        std::string     m_Name;
    };

    // -------------------------------------------------------------------------
    // VideoCodecDescriptor — video codec descriptor
    //
    // AMD: ssdk::VideoCodecDescriptor
    //   - Inherits CodecDescriptor
    //   - m_Resolution (AMFSize), m_FrameRate (AMFRate)
    //
    // NimbusStream additions:
    //   - m_Profile, m_Level (for NVENC configuration)
    //   - m_BitDepth (8 or 10, for HDR)
    //   - m_SdpProfileLevelId (WebRTC SDP negotiation)
    // -------------------------------------------------------------------------

    class VideoCodecDescriptor : public CodecDescriptor
    {
    public:
        VideoCodecDescriptor() = default;
        VideoCodecDescriptor(const std::string& name, const NSize& resolution, const NRate& frameRate) :
            CodecDescriptor(name),
            m_Resolution(resolution),
            m_FrameRate(frameRate)
        {}

        inline const NSize& GetResolution() const noexcept     { return m_Resolution; }
        inline void SetResolution(const NSize& resolution) noexcept { m_Resolution = resolution; }

        inline const NRate& GetFrameRate() const noexcept       { return m_FrameRate; }
        inline void SetFrameRate(const NRate& framerate) noexcept { m_FrameRate = framerate; }

        // NimbusStream additions for NVENC / WebRTC
        inline uint8_t  GetProfile() const noexcept             { return m_Profile; }
        inline void     SetProfile(uint8_t profile) noexcept    { m_Profile = profile; }

        inline uint8_t  GetLevel() const noexcept               { return m_Level; }
        inline void     SetLevel(uint8_t level) noexcept        { m_Level = level; }

        inline uint8_t  GetBitDepth() const noexcept            { return m_BitDepth; }
        inline void     SetBitDepth(uint8_t depth) noexcept     { m_BitDepth = depth; }

        inline const std::string& GetSdpProfileLevelId() const noexcept { return m_SdpProfileLevelId; }
        inline void SetSdpProfileLevelId(const std::string& id) noexcept { m_SdpProfileLevelId = id; }

    protected:
        NSize           m_Resolution    = NConstructSize(0, 0);
        NRate           m_FrameRate     = NConstructRate(0, 1);
        uint8_t         m_Profile       = 0;
        uint8_t         m_Level         = 0;
        uint8_t         m_BitDepth      = 8;
        std::string     m_SdpProfileLevelId;
    };

    // -------------------------------------------------------------------------
    // AudioCodecDescriptor — audio codec descriptor
    //
    // AMD: ssdk::AudioCodecDescriptor
    //   - Inherits CodecDescriptor
    //   - m_SamplingRate (44100), m_Channels (2), m_Layout (3 = L+R)
    // -------------------------------------------------------------------------

    class AudioCodecDescriptor : public CodecDescriptor
    {
    public:
        AudioCodecDescriptor() = default;
        AudioCodecDescriptor(const std::string& name, uint32_t samplingRate, uint32_t channels, uint32_t layout) :
            CodecDescriptor(name),
            m_SamplingRate(samplingRate),
            m_Channels(channels),
            m_Layout(layout)
        {}

        inline uint32_t GetSamplingRate() const noexcept        { return m_SamplingRate; }
        inline void     SetSamplingRate(uint32_t rate) noexcept { m_SamplingRate = rate; }

        inline uint32_t GetChannels() const noexcept            { return m_Channels; }
        inline void     SetChannels(uint32_t ch) noexcept       { m_Channels = ch; }

        inline uint32_t GetLayout() const noexcept              { return m_Layout; }
        inline void     SetLayout(uint32_t layout) noexcept     { m_Layout = layout; }

    protected:
        uint32_t        m_SamplingRate  = 44100;
        uint32_t        m_Channels      = 2;        // Stereo
        uint32_t        m_Layout        = 3;        // Left + Right
    };

} // namespace nsdk

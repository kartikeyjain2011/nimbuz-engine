/*
 * NimbusStream SDK — Stream Start/Stop Messages
 *
 * AMD reference: sdk/transports/transport-amd/messages/service/StartStop.h (101 lines)
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * AMD's StartStop.h defines:
 *   - StartRequest: client->server stream start with full display/codec parameters
 *     (display model, resolution, framerate, bitrate, IPD, aspect ratio,
 *      video/audio codec, channel layout, client display size, stream IDs,
 *      ack flags for video/audio init)
 *   - StopRequest: client->server stream stop with video/audio stream IDs
 *
 * NimbusStream changes:
 *   - JSONParser -> nlohmann::json
 *   - Same wire format: [opcode byte][JSON payload]
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
#endif

#include "transports/transport-nimbus/messages/Message.h"
#include "transports/transport-common/Transport.h"

#include <string>

namespace nsdk::transport_nimbus
{
    // =========================================================================
    // StartRequest — client->server stream start
    //
    // AMD: nsdk::transport_amd::StartRequest
    //   Full display/codec parameters for stream negotiation.
    // =========================================================================

    class StartRequest : public Message
    {
    public:
        StartRequest();
        StartRequest(const std::string& displayModel, int32_t displayWidth, int32_t displayHeight, float framerate,
                     int64_t bitrate, float interpupillaryDistance, float aspectRatio, bool bSeparateEyeProcessing,
                     const char* videoCodec, bool bNonLinearScalingSupported, const char* audioCodec,
                     int64_t audioChannels, int64_t audioChannelLayout, int32_t displayClientWidth,
                     int32_t displayClientHeight, transport_common::StreamID videoStreamID,
                     transport_common::StreamID audioStreamID);

        virtual bool FromJSON(const nlohmann::json& root) override;

        inline int32_t GetDisplayWidth() const noexcept { return m_DisplayWidth; }
        inline int32_t GetDisplayHeight() const noexcept { return m_DisplayHeight; }
        inline int64_t GetBitrate() const noexcept { return m_Bitrate; }
        inline float GetFrameRate() const noexcept { return m_FrameRate; }
        inline float GetInterpupillaryDistance() const noexcept { return m_InterpupillaryDistance; }
        inline float GetAspectRatio() const noexcept { return m_AspectRatio; }
        inline const std::string& GetDisplayModel() const noexcept { return m_DisplayModel; }

        inline bool GetSeparateEyeProcessing() const noexcept { return m_bSeparateEyeProcessing; }

        inline const std::string& GetVideoCodec() const noexcept { return m_VideoCodec; }
        inline bool GetNonLinearScalingSupported() const noexcept { return m_bNonLinearScalingSupported; }

        inline int64_t GetAudioChannels() const noexcept { return m_AudioChannels; }
        inline int64_t GetAudioChannelLayout() const noexcept { return m_AudioChannelLayout; }
        inline const std::string& GetAudioCodec() const noexcept { return m_AudioCodec; }

        inline bool IsVideoInitAckRequired() const noexcept { return m_VideoAck; }
        inline bool IsAudioInitAckRequired() const noexcept { return m_AudioAck; }

        inline int32_t GetClientDisplayWidth() const noexcept { return m_ClientDisplayWidth; }
        inline int32_t GetClientDisplayHeight() const noexcept { return m_ClientDisplayHeight; }

        inline transport_common::StreamID GetVideoStreamID() const noexcept { return m_VideoStreamID; }
        inline transport_common::StreamID GetAudioStreamID() const noexcept { return m_AudioStreamID; }

    private:
        int32_t     m_DisplayWidth = 0;
        int32_t     m_DisplayHeight = 0;
        int64_t     m_Bitrate = 0;
        float       m_FrameRate = 0;
        float       m_AspectRatio = 1;
        std::string m_DisplayModel;
        std::string m_VideoCodec;
        std::string m_AudioCodec;

        bool        m_bSeparateEyeProcessing = true;
        float       m_InterpupillaryDistance = 0.063f;
        bool        m_bNonLinearScalingSupported = false;

        int64_t     m_AudioChannels = 2;
        int64_t     m_AudioChannelLayout = 3;

        bool        m_VideoAck = false;
        bool        m_AudioAck = false;

        int32_t     m_ClientDisplayWidth = 0;
        int32_t     m_ClientDisplayHeight = 0;

        transport_common::StreamID m_VideoStreamID = transport_common::DEFAULT_STREAM;
        transport_common::StreamID m_AudioStreamID = transport_common::DEFAULT_STREAM;
    };

    // =========================================================================
    // StopRequest — client->server stream stop
    //
    // AMD: nsdk::transport_amd::StopRequest
    //   Signals the server to stop streaming specific video/audio streams.
    // =========================================================================

    class StopRequest : public Message
    {
    public:
        StopRequest();
        StopRequest(transport_common::StreamID videoStreamID, transport_common::StreamID audioStreamID);

        virtual bool FromJSON(const nlohmann::json& root) override;

        inline transport_common::StreamID GetVideoStreamID() const noexcept { return m_VideoStreamID; }
        inline transport_common::StreamID GetAudioStreamID() const noexcept { return m_AudioStreamID; }

    private:
        transport_common::StreamID m_VideoStreamID = transport_common::DEFAULT_STREAM;
        transport_common::StreamID m_AudioStreamID = transport_common::DEFAULT_STREAM;
    };

} // namespace nsdk::transport_nimbus

/*
 * NimbusStream SDK — Start/Stop Request Messages
 * AMD ref: messages/service/StartStop.cpp (203 lines)
 * Namespace: nsdk::transport_nimbus
 *
 * StartRequest: client subscribes to video/audio streams with display params,
 * codec preferences, bitrate, framerate, IPD, aspect ratio, channel layout.
 * StopRequest: client unsubscribes from video/audio streams.
 * Both serialize to JSON wire format.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "StartStop.h"
#include "../../Channels.h"
#include "NLog.h"

namespace nsdk::transport_nimbus
{
    static constexpr const char* TAG_DISPLAY_MODEL       = "DisplayModel";
    static constexpr const char* TAG_DISPLAY_WIDTH       = "DisplayWidth";
    static constexpr const char* TAG_DISPLAY_HEIGHT      = "DisplayHeight";
    static constexpr const char* TAG_CLIENT_DISPLAY_W    = "ClientDisplayWidth";
    static constexpr const char* TAG_CLIENT_DISPLAY_H    = "ClientDisplayHeight";
    static constexpr const char* TAG_VIDEO_BITRATE       = "Bitrate";
    static constexpr const char* TAG_VIDEO_FRAMERATE     = "FrameRate";
    static constexpr const char* TAG_VIDEO_IPD           = "InterpupillaryDistance";
    static constexpr const char* TAG_VIDEO_ASPECT        = "AspectRatio";
    static constexpr const char* TAG_VIDEO_SEP_EYES      = "SeparateEyeProcessing";
    static constexpr const char* TAG_VIDEO_CODEC         = "VideoCodec";
    static constexpr const char* TAG_VIDEO_STREAM_ID     = "VideoStreamID";
    static constexpr const char* TAG_VIDEO_INIT_ACK      = "VideoInitAck";
    static constexpr const char* TAG_NON_LINEAR_SCALE    = "NonLinearScalingSupported";
    static constexpr const char* TAG_AUDIO_CODEC         = "AudioCodec";
    static constexpr const char* TAG_AUDIO_CHANNELS      = "AudioChannels";
    static constexpr const char* TAG_AUDIO_LAYOUT        = "AudioChannelLayout";
    static constexpr const char* TAG_AUDIO_STREAM_ID     = "AudioStreamID";
    static constexpr const char* TAG_AUDIO_INIT_ACK      = "AudioInitAck";

    // ─────────────────────────────────────────────────────────────────────────
    // StartRequest
    // ─────────────────────────────────────────────────────────────────────────

    StartRequest::StartRequest()
        : Message(static_cast<uint8_t>(SERVICE_OP_CODE::START))
    {
    }

    StartRequest::StartRequest(
        const std::string& displayModel, int32_t displayWidth, int32_t displayHeight,
        float framerate, int64_t bitrate, float ipd, float aspectRatio,
        bool separateEyes, const char* videoCodec, bool nonLinearScaling,
        const char* audioCodec, int64_t audioChannels, int64_t audioLayout,
        int32_t clientDisplayW, int32_t clientDisplayH,
        transport_common::StreamID videoStreamID,
        transport_common::StreamID audioStreamID)
        : Message(static_cast<uint8_t>(SERVICE_OP_CODE::START))
        , m_DisplayWidth(displayWidth)
        , m_DisplayHeight(displayHeight)
        , m_Bitrate(bitrate)
        , m_FrameRate(framerate)
        , m_AspectRatio(aspectRatio)
        , m_DisplayModel(displayModel)
        , m_bSeparateEyeProcessing(separateEyes)
        , m_InterpupillaryDistance(ipd)
        , m_bNonLinearScalingSupported(nonLinearScaling)
        , m_AudioChannels(audioChannels)
        , m_AudioChannelLayout(audioLayout)
        , m_ClientDisplayWidth(clientDisplayW)
        , m_ClientDisplayHeight(clientDisplayH)
        , m_VideoStreamID(videoStreamID)
        , m_AudioStreamID(audioStreamID)
    {
        if (videoCodec != nullptr) m_VideoCodec = videoCodec;
        if (audioCodec != nullptr) m_AudioCodec = audioCodec;

        nlohmann::json root = nlohmann::json::object();

        // Video parameters
        if (!m_DisplayModel.empty())
            root[TAG_DISPLAY_MODEL] = m_DisplayModel;
        root[TAG_DISPLAY_WIDTH] = m_DisplayWidth;
        root[TAG_DISPLAY_HEIGHT] = m_DisplayHeight;
        root[TAG_VIDEO_BITRATE] = m_Bitrate;
        root[TAG_VIDEO_FRAMERATE] = m_FrameRate;
        root[TAG_VIDEO_ASPECT] = m_AspectRatio;
        root[TAG_VIDEO_IPD] = m_InterpupillaryDistance;
        root[TAG_VIDEO_SEP_EYES] = m_bSeparateEyeProcessing;
        root[TAG_NON_LINEAR_SCALE] = m_bNonLinearScalingSupported;
        root[TAG_VIDEO_INIT_ACK] = true;
        if (!m_VideoCodec.empty())
            root[TAG_VIDEO_CODEC] = m_VideoCodec;
        if (m_ClientDisplayWidth != 0)
            root[TAG_CLIENT_DISPLAY_W] = m_ClientDisplayWidth;
        if (m_ClientDisplayHeight != 0)
            root[TAG_CLIENT_DISPLAY_H] = m_ClientDisplayHeight;

        // Audio parameters
        root[TAG_AUDIO_CHANNELS] = m_AudioChannels;
        root[TAG_AUDIO_LAYOUT] = m_AudioChannelLayout;
        root[TAG_AUDIO_INIT_ACK] = false;
        if (!m_AudioCodec.empty())
            root[TAG_AUDIO_CODEC] = m_AudioCodec;

        // Stream IDs
        if (videoStreamID != transport_common::DEFAULT_STREAM)
            root[TAG_VIDEO_STREAM_ID] = m_VideoStreamID;
        if (audioStreamID != transport_common::DEFAULT_STREAM)
            root[TAG_AUDIO_STREAM_ID] = m_AudioStreamID;

        m_Data += root.dump();
    }

    bool StartRequest::FromJSON(const nlohmann::json& root)
    {
        if (root.contains(TAG_DISPLAY_MODEL) && root[TAG_DISPLAY_MODEL].is_string())
            m_DisplayModel = root[TAG_DISPLAY_MODEL].get<std::string>();
        if (root.contains(TAG_DISPLAY_WIDTH) && root[TAG_DISPLAY_WIDTH].is_number_integer())
            m_DisplayWidth = root[TAG_DISPLAY_WIDTH].get<int32_t>();
        if (root.contains(TAG_DISPLAY_HEIGHT) && root[TAG_DISPLAY_HEIGHT].is_number_integer())
            m_DisplayHeight = root[TAG_DISPLAY_HEIGHT].get<int32_t>();
        if (root.contains(TAG_VIDEO_ASPECT) && root[TAG_VIDEO_ASPECT].is_number())
            m_AspectRatio = root[TAG_VIDEO_ASPECT].get<float>();
        if (root.contains(TAG_VIDEO_BITRATE) && root[TAG_VIDEO_BITRATE].is_number_integer())
            m_Bitrate = root[TAG_VIDEO_BITRATE].get<int64_t>();
        if (root.contains(TAG_VIDEO_FRAMERATE) && root[TAG_VIDEO_FRAMERATE].is_number())
            m_FrameRate = root[TAG_VIDEO_FRAMERATE].get<float>();
        if (root.contains(TAG_VIDEO_CODEC) && root[TAG_VIDEO_CODEC].is_string())
            m_VideoCodec = root[TAG_VIDEO_CODEC].get<std::string>();
        if (root.contains(TAG_VIDEO_IPD) && root[TAG_VIDEO_IPD].is_number())
            m_InterpupillaryDistance = root[TAG_VIDEO_IPD].get<float>();
        if (root.contains(TAG_VIDEO_SEP_EYES) && root[TAG_VIDEO_SEP_EYES].is_boolean())
            m_bSeparateEyeProcessing = root[TAG_VIDEO_SEP_EYES].get<bool>();
        if (root.contains(TAG_NON_LINEAR_SCALE) && root[TAG_NON_LINEAR_SCALE].is_boolean())
            m_bNonLinearScalingSupported = root[TAG_NON_LINEAR_SCALE].get<bool>();
        if (root.contains(TAG_AUDIO_CHANNELS) && root[TAG_AUDIO_CHANNELS].is_number_integer())
            m_AudioChannels = root[TAG_AUDIO_CHANNELS].get<int64_t>();
        if (root.contains(TAG_AUDIO_LAYOUT) && root[TAG_AUDIO_LAYOUT].is_number_integer())
            m_AudioChannelLayout = root[TAG_AUDIO_LAYOUT].get<int64_t>();
        if (root.contains(TAG_AUDIO_CODEC) && root[TAG_AUDIO_CODEC].is_string())
            m_AudioCodec = root[TAG_AUDIO_CODEC].get<std::string>();
        if (root.contains(TAG_VIDEO_INIT_ACK) && root[TAG_VIDEO_INIT_ACK].is_boolean())
            m_VideoAck = root[TAG_VIDEO_INIT_ACK].get<bool>();
        if (root.contains(TAG_AUDIO_INIT_ACK) && root[TAG_AUDIO_INIT_ACK].is_boolean())
            m_AudioAck = root[TAG_AUDIO_INIT_ACK].get<bool>();

        if (root.contains(TAG_CLIENT_DISPLAY_W) && root[TAG_CLIENT_DISPLAY_W].is_number_integer())
            m_ClientDisplayWidth = root[TAG_CLIENT_DISPLAY_W].get<int32_t>();
        else
            m_ClientDisplayWidth = m_DisplayWidth;
        if (root.contains(TAG_CLIENT_DISPLAY_H) && root[TAG_CLIENT_DISPLAY_H].is_number_integer())
            m_ClientDisplayHeight = root[TAG_CLIENT_DISPLAY_H].get<int32_t>();
        else
            m_ClientDisplayHeight = m_DisplayHeight;
        if (root.contains(TAG_VIDEO_STREAM_ID) && root[TAG_VIDEO_STREAM_ID].is_number_integer())
            m_VideoStreamID = root[TAG_VIDEO_STREAM_ID].get<int64_t>();
        else
            m_VideoStreamID = transport_common::DEFAULT_STREAM;
        if (root.contains(TAG_AUDIO_STREAM_ID) && root[TAG_AUDIO_STREAM_ID].is_number_integer())
            m_AudioStreamID = root[TAG_AUDIO_STREAM_ID].get<int64_t>();
        else
            m_AudioStreamID = transport_common::DEFAULT_STREAM;

        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // StopRequest
    // ─────────────────────────────────────────────────────────────────────────

    StopRequest::StopRequest()
        : Message(static_cast<uint8_t>(SERVICE_OP_CODE::STOP))
    {
    }

    StopRequest::StopRequest(
        transport_common::StreamID videoStreamID,
        transport_common::StreamID audioStreamID)
        : Message(static_cast<uint8_t>(SERVICE_OP_CODE::STOP))
        , m_VideoStreamID(videoStreamID)
        , m_AudioStreamID(audioStreamID)
    {
        nlohmann::json root = nlohmann::json::object();

        if (videoStreamID != transport_common::DEFAULT_STREAM)
            root[TAG_VIDEO_STREAM_ID] = m_VideoStreamID;
        if (audioStreamID != transport_common::DEFAULT_STREAM)
            root[TAG_AUDIO_STREAM_ID] = m_AudioStreamID;

        m_Data += root.dump();
    }

    bool StopRequest::FromJSON(const nlohmann::json& root)
    {
        if (root.contains(TAG_VIDEO_STREAM_ID) && root[TAG_VIDEO_STREAM_ID].is_number_integer())
            m_VideoStreamID = root[TAG_VIDEO_STREAM_ID].get<int64_t>();
        else
            m_VideoStreamID = transport_common::DEFAULT_STREAM;
        if (root.contains(TAG_AUDIO_STREAM_ID) && root[TAG_AUDIO_STREAM_ID].is_number_integer())
            m_AudioStreamID = root[TAG_AUDIO_STREAM_ID].get<int64_t>();
        else
            m_AudioStreamID = transport_common::DEFAULT_STREAM;

        return true;
    }

} // namespace nsdk::transport_nimbus

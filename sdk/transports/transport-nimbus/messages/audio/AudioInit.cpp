/*
 * NimbusStream SDK — Audio Init Message
 * AMD ref: messages/audio/AudioInit.cpp (154 lines)
 * Namespace: nsdk::transport_nimbus
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "AudioInit.h"
#include "../../Channels.h"
#include "NLog.h"

namespace nsdk::transport_nimbus
{
    static constexpr const char* TAG_SAMPLE_RATE    = "SampleRate";
    static constexpr const char* TAG_CHANNELS       = "Channels";
    static constexpr const char* TAG_LAYOUT         = "ChannelLayout";
    static constexpr const char* TAG_FORMAT         = "Format";
    static constexpr const char* TAG_CODEC_ID       = "CodecID";
    static constexpr const char* TAG_AUDIOINIT_ID   = "ID";
    static constexpr const char* TAG_STREAM_ID      = "StreamID";
    static constexpr const char* TAG_ACK            = "Ack";
    static constexpr const char* DEFAULT_CODEC      = "aac";

    // ── AudioInit ────────────────────────────────────────────────────────────

    AudioInit::AudioInit()
        : Message(static_cast<uint8_t>(AUDIO_OP_CODE::INIT))
    {
    }

    AudioInit::AudioInit(
        npts id, const char* codecID, int32_t format,
        int32_t sampleRate, int32_t channels, int32_t layout,
        transport_common::StreamID streamID)
        : Message(static_cast<uint8_t>(AUDIO_OP_CODE::INIT))
        , m_iSampleRate(sampleRate), m_iChannels(channels)
        , m_iChannelLayout(layout), m_CodecID(codecID)
        , m_iFormat(format), m_ID(id), m_StreamID(streamID)
    {
        nlohmann::json root = nlohmann::json::object();

        root[TAG_SAMPLE_RATE] = sampleRate;
        root[TAG_CHANNELS] = channels;
        root[TAG_LAYOUT] = layout;
        root[TAG_FORMAT] = format;
        root[TAG_CODEC_ID] = codecID;
        root[TAG_AUDIOINIT_ID] = id;
        if (streamID != transport_common::DEFAULT_STREAM)
            root[TAG_STREAM_ID] = m_StreamID;

        m_Data += root.dump();
    }

    bool AudioInit::FromJSON(const nlohmann::json& root)
    {
        if (root.contains(TAG_SAMPLE_RATE) && root[TAG_SAMPLE_RATE].is_number_integer())
            m_iSampleRate = root[TAG_SAMPLE_RATE].get<int32_t>();
        if (root.contains(TAG_CHANNELS) && root[TAG_CHANNELS].is_number_integer())
            m_iChannels = root[TAG_CHANNELS].get<int32_t>();
        if (root.contains(TAG_LAYOUT) && root[TAG_LAYOUT].is_number_integer())
            m_iChannelLayout = root[TAG_LAYOUT].get<int32_t>();
        if (root.contains(TAG_FORMAT) && root[TAG_FORMAT].is_number_integer())
            m_iFormat = root[TAG_FORMAT].get<int32_t>();
        if (root.contains(TAG_AUDIOINIT_ID) && root[TAG_AUDIOINIT_ID].is_number_integer())
            m_ID = root[TAG_AUDIOINIT_ID].get<int64_t>();
        if (root.contains(TAG_CODEC_ID) && root[TAG_CODEC_ID].is_string())
            m_CodecID = root[TAG_CODEC_ID].get<std::string>();
        else
            m_CodecID = DEFAULT_CODEC;
        if (root.contains(TAG_STREAM_ID) && root[TAG_STREAM_ID].is_number_integer())
            m_StreamID = root[TAG_STREAM_ID].get<int64_t>();
        else
            m_StreamID = transport_common::DEFAULT_STREAM;
        return true;
    }

    // ── AudioInitAck ─────────────────────────────────────────────────────────

    AudioInitAck::AudioInitAck()
        : Message(static_cast<uint8_t>(AUDIO_OP_CODE::INIT_ACK))
    {
    }

    AudioInitAck::AudioInitAck(
        npts id, bool ack, transport_common::StreamID streamID)
        : Message(static_cast<uint8_t>(AUDIO_OP_CODE::INIT_ACK))
        , m_ID(id), m_Ack(ack), m_StreamID(streamID)
    {
        nlohmann::json root = nlohmann::json::object();

        root[TAG_AUDIOINIT_ID] = m_ID;
        root[TAG_ACK] = m_Ack;
        if (streamID != transport_common::DEFAULT_STREAM)
            root[TAG_STREAM_ID] = m_StreamID;

        m_Data += root.dump();
    }

    bool AudioInitAck::FromJSON(const nlohmann::json& root)
    {
        if (root.contains(TAG_AUDIOINIT_ID) && root[TAG_AUDIOINIT_ID].is_number_integer())
            m_ID = root[TAG_AUDIOINIT_ID].get<int64_t>();
        if (root.contains(TAG_ACK) && root[TAG_ACK].is_boolean())
            m_Ack = root[TAG_ACK].get<bool>();
        if (root.contains(TAG_STREAM_ID) && root[TAG_STREAM_ID].is_number_integer())
            m_StreamID = root[TAG_STREAM_ID].get<int64_t>();
        else
            m_StreamID = transport_common::DEFAULT_STREAM;
        return true;
    }

    // ── AudioInitRequest ─────────────────────────────────────────────────────

    AudioInitRequest::AudioInitRequest()
        : Message(static_cast<uint8_t>(AUDIO_OP_CODE::INIT_REQUEST))
    {
        nlohmann::json root = nlohmann::json::object();
        m_Data += root.dump();
    }

    AudioInitRequest::AudioInitRequest(transport_common::StreamID streamID)
        : Message(static_cast<uint8_t>(AUDIO_OP_CODE::INIT_REQUEST))
        , m_StreamID(streamID)
    {
        nlohmann::json root = nlohmann::json::object();
        if (streamID != transport_common::DEFAULT_STREAM)
            root[TAG_STREAM_ID] = m_StreamID;
        m_Data += root.dump();
    }

    bool AudioInitRequest::FromJSON(const nlohmann::json& root)
    {
        if (root.contains(TAG_STREAM_ID) && root[TAG_STREAM_ID].is_number_integer())
            m_StreamID = root[TAG_STREAM_ID].get<int64_t>();
        else
            m_StreamID = transport_common::DEFAULT_STREAM;
        return true;
    }

} // namespace nsdk::transport_nimbus

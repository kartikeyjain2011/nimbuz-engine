/*
 * NimbusStream SDK — Update Request Message
 * AMD ref: messages/service/Update.cpp (112 lines)
 * Namespace: nsdk::transport_nimbus
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "Update.h"
#include "../../Channels.h"
#include "NLog.h"

namespace nsdk::transport_nimbus
{
    static constexpr const char* TAG_UPDATE_BITRATE    = "Bitrate";
    static constexpr const char* TAG_UPDATE_FRAMERATE  = "FrameRate";
    static constexpr const char* TAG_UPDATE_RESOLUTION = "Resolution";
    static constexpr const char* TAG_STREAM_ID         = "StreamID";

    UpdateRequest::UpdateRequest()
        : Message(static_cast<uint8_t>(SERVICE_OP_CODE::UPDATE))
    {
    }

    UpdateRequest::UpdateRequest(
        transport_common::StreamID streamID, float framerate)
        : Message(static_cast<uint8_t>(SERVICE_OP_CODE::UPDATE))
        , m_FrameRate(framerate), m_StreamID(streamID)
    {
        nlohmann::json root = nlohmann::json::object();

        root[TAG_UPDATE_FRAMERATE] = m_FrameRate;
        if (m_StreamID != transport_common::DEFAULT_STREAM)
            root[TAG_STREAM_ID] = m_StreamID;

        m_Data += root.dump();
    }

    UpdateRequest::UpdateRequest(
        transport_common::StreamID streamID, int64_t bitrate)
        : Message(static_cast<uint8_t>(SERVICE_OP_CODE::UPDATE))
        , m_Bitrate(bitrate), m_StreamID(streamID)
    {
        nlohmann::json root = nlohmann::json::object();

        root[TAG_UPDATE_BITRATE] = m_Bitrate;
        if (m_StreamID != transport_common::DEFAULT_STREAM)
            root[TAG_STREAM_ID] = m_StreamID;

        m_Data += root.dump();
    }

    UpdateRequest::UpdateRequest(
        transport_common::StreamID streamID, float framerate,
        const NSize& resolution, int64_t bitrate)
        : Message(static_cast<uint8_t>(SERVICE_OP_CODE::UPDATE))
        , m_FrameRate(framerate), m_Resolution(resolution)
        , m_Bitrate(bitrate), m_StreamID(streamID)
    {
        nlohmann::json root = nlohmann::json::object();

        if (framerate != 0)
            root[TAG_UPDATE_FRAMERATE] = framerate;
        if (resolution.width > 0 && resolution.height > 0)
        {
            nlohmann::json res = nlohmann::json::object();
            res["width"] = resolution.width;
            res["height"] = resolution.height;
            root[TAG_UPDATE_RESOLUTION] = res;
        }
        if (bitrate > 0)
            root[TAG_UPDATE_BITRATE] = bitrate;
        if (m_StreamID != transport_common::DEFAULT_STREAM)
            root[TAG_STREAM_ID] = m_StreamID;

        m_Data += root.dump();
    }

    bool UpdateRequest::FromJSON(const nlohmann::json& root)
    {
        if (root.contains(TAG_UPDATE_FRAMERATE) && root[TAG_UPDATE_FRAMERATE].is_number())
            m_FrameRate = root[TAG_UPDATE_FRAMERATE].get<float>();
        if (root.contains(TAG_UPDATE_RESOLUTION) && root[TAG_UPDATE_RESOLUTION].is_object())
        {
            const auto& res = root[TAG_UPDATE_RESOLUTION];
            if (res.contains("width") && res["width"].is_number_integer())
                m_Resolution.width = res["width"].get<int32_t>();
            if (res.contains("height") && res["height"].is_number_integer())
                m_Resolution.height = res["height"].get<int32_t>();
        }
        if (root.contains(TAG_UPDATE_BITRATE) && root[TAG_UPDATE_BITRATE].is_number_integer())
            m_Bitrate = root[TAG_UPDATE_BITRATE].get<int64_t>();
        if (root.contains(TAG_STREAM_ID) && root[TAG_STREAM_ID].is_number_integer())
            m_StreamID = root[TAG_STREAM_ID].get<int64_t>();
        else
            m_StreamID = transport_common::DEFAULT_STREAM;
        return true;
    }

} // namespace nsdk::transport_nimbus

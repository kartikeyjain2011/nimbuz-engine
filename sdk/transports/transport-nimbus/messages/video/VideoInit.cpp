/*
 * NimbusStream SDK — Video Init Message Implementation
 *
 * AMD reference: sdk/transports/transport-amd/messages/video/VideoInit.cpp
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * Wire format: [VIDEO_OP_CODE::INIT][JSON with Width, Height, Viewport, CodecID, etc.]
 * Replaces JSONParser with nlohmann/json. Same JSON tag names for compatibility.
 *
 * MIT License
 * Copyright (c) 2025 NimbusPlay. All rights reserved.
 */

#include "VideoInit.h"
#include "transports/transport-nimbus/Channels.h"

namespace nsdk::transport_nimbus
{
    static constexpr const char* TAG_VIDEOINIT_WIDTH = "Width";
    static constexpr const char* TAG_VIDEOINIT_HEIGHT = "Height";
    static constexpr const char* TAG_VIDEOINIT_VIEWPORT = "Viewport";
    static constexpr const char* TAG_VIDEOINIT_CODECID = "CodecID";
    static constexpr const char* TAG_VIDEOINIT_NLSCALING = "NonLinearScaling";
    static constexpr const char* TAG_VIDEOINIT_BITDEPTH = "BitDepth";
    static constexpr const char* TAG_VIDEOINIT_ID = "ID";
    static constexpr const char* TAG_STREAM_ID = "StreamID";

    // -------------------------------------------------------------------------
    // VideoInit
    // -------------------------------------------------------------------------

    VideoInit::VideoInit() :
        Message(uint8_t(VIDEO_OP_CODE::INIT))
    {
    }

    VideoInit::VideoInit(npts id, const char* codecID, int32_t width, int32_t height,
                         NRect viewport, bool bNonLinearScaling, int32_t bitDepth,
                         transport_common::StreamID streamID) :
        Message(uint8_t(VIDEO_OP_CODE::INIT)),
        m_ID(id),
        m_CodecID(codecID),
        m_iWidth(width),
        m_iHeight(height),
        m_Viewport(viewport),
        m_bNonLinearScaling(bNonLinearScaling),
        m_iBitDepth(bitDepth),
        m_streamID(streamID)
    {
        nlohmann::json root;
        root[TAG_VIDEOINIT_WIDTH] = m_iWidth;
        root[TAG_VIDEOINIT_HEIGHT] = m_iHeight;
        root[TAG_VIDEOINIT_VIEWPORT] = {
            {"left", m_Viewport.left}, {"top", m_Viewport.top},
            {"right", m_Viewport.right}, {"bottom", m_Viewport.bottom}
        };
        root[TAG_VIDEOINIT_CODECID] = m_CodecID;
        root[TAG_VIDEOINIT_NLSCALING] = m_bNonLinearScaling;
        root[TAG_VIDEOINIT_BITDEPTH] = m_iBitDepth;
        root[TAG_VIDEOINIT_ID] = m_ID;
        if (streamID != transport_common::DEFAULT_STREAM)
        {
            root[TAG_STREAM_ID] = m_streamID;
        }
        m_Data += root.dump();
    }

    bool VideoInit::FromJSON(const nlohmann::json& root)
    {
        if (root.contains(TAG_VIDEOINIT_WIDTH))     root.at(TAG_VIDEOINIT_WIDTH).get_to(m_iWidth);
        if (root.contains(TAG_VIDEOINIT_HEIGHT))    root.at(TAG_VIDEOINIT_HEIGHT).get_to(m_iHeight);

        if (root.contains(TAG_VIDEOINIT_VIEWPORT))
        {
            const auto& vp = root.at(TAG_VIDEOINIT_VIEWPORT);
            m_Viewport.left   = vp.value("left", 0);
            m_Viewport.top    = vp.value("top", 0);
            m_Viewport.right  = vp.value("right", m_iWidth);
            m_Viewport.bottom = vp.value("bottom", m_iHeight);
        }
        else
        {
            m_Viewport = {0, 0, m_iWidth, m_iHeight};
        }

        if (root.contains(TAG_VIDEOINIT_CODECID))   root.at(TAG_VIDEOINIT_CODECID).get_to(m_CodecID);
        if (root.contains(TAG_VIDEOINIT_NLSCALING))  root.at(TAG_VIDEOINIT_NLSCALING).get_to(m_bNonLinearScaling);
        if (root.contains(TAG_VIDEOINIT_BITDEPTH))   root.at(TAG_VIDEOINIT_BITDEPTH).get_to(m_iBitDepth);
        if (root.contains(TAG_VIDEOINIT_ID))         root.at(TAG_VIDEOINIT_ID).get_to(m_ID);

        if (root.contains(TAG_STREAM_ID))
            root.at(TAG_STREAM_ID).get_to(m_streamID);
        else
            m_streamID = transport_common::DEFAULT_STREAM;

        return true;
    }

    // -------------------------------------------------------------------------
    // VideoInitAck
    // -------------------------------------------------------------------------

    static constexpr const char* TAG_ACK = "Ack";

    VideoInitAck::VideoInitAck() :
        Message(uint8_t(VIDEO_OP_CODE::INIT_ACK))
    {
    }

    VideoInitAck::VideoInitAck(npts id, bool ack, transport_common::StreamID streamID) :
        Message(uint8_t(VIDEO_OP_CODE::INIT_ACK)),
        m_ID(id),
        m_Ack(ack),
        m_streamID(streamID)
    {
        nlohmann::json root;
        root[TAG_VIDEOINIT_ID] = m_ID;
        root[TAG_ACK] = m_Ack;
        if (streamID != transport_common::DEFAULT_STREAM)
        {
            root[TAG_STREAM_ID] = m_streamID;
        }
        m_Data += root.dump();
    }

    bool VideoInitAck::FromJSON(const nlohmann::json& root)
    {
        if (root.contains(TAG_VIDEOINIT_ID)) root.at(TAG_VIDEOINIT_ID).get_to(m_ID);
        if (root.contains(TAG_ACK))          root.at(TAG_ACK).get_to(m_Ack);

        if (root.contains(TAG_STREAM_ID))
            root.at(TAG_STREAM_ID).get_to(m_streamID);
        else
            m_streamID = transport_common::DEFAULT_STREAM;

        return true;
    }

    // -------------------------------------------------------------------------
    // VideoInitRequest
    // -------------------------------------------------------------------------

    VideoInitRequest::VideoInitRequest() :
        Message(uint8_t(VIDEO_OP_CODE::INIT_REQUEST))
    {
        nlohmann::json root = nlohmann::json::object();
        m_Data += root.dump();
    }

    VideoInitRequest::VideoInitRequest(transport_common::StreamID streamID) :
        Message(uint8_t(VIDEO_OP_CODE::INIT_REQUEST)),
        m_streamID(streamID)
    {
        nlohmann::json root = nlohmann::json::object();
        if (streamID != transport_common::DEFAULT_STREAM)
        {
            root[TAG_STREAM_ID] = m_streamID;
        }
        m_Data += root.dump();
    }

    bool VideoInitRequest::FromJSON(const nlohmann::json& root)
    {
        if (root.contains(TAG_STREAM_ID))
            root.at(TAG_STREAM_ID).get_to(m_streamID);
        else
            m_streamID = transport_common::DEFAULT_STREAM;

        return true;
    }

} // namespace nsdk::transport_nimbus

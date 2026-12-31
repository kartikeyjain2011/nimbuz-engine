/*
 * NimbusStream SDK — Video Data Message Implementation
 *
 * AMD reference: sdk/transports/transport-amd/messages/video/VideoData.cpp
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * MIT License
 * Copyright (c) 2025 NimbusPlay. All rights reserved.
 */

#include "VideoData.h"
#include "transports/transport-nimbus/Channels.h"

namespace nsdk::transport_nimbus
{
    static constexpr const char* TAG_PTS = "pts";
    static constexpr const char* TAG_PTS_SENSOR = "ptsSensor";
    static constexpr const char* TAG_PTS_SERVER_LAT = "ptsServerLat";
    static constexpr const char* TAG_PTS_ENCODER_LAT = "ptsEncoderLat";
    static constexpr const char* TAG_COMP_FRAME_SIZE = "cmpFrmSize";
    static constexpr const char* TAG_COMP_FRAME_TYPE = "frmType";
    static constexpr const char* TAG_COMP_ENCODED_FRAME_TYPE = "encType";
    static constexpr const char* TAG_PTS_SEND_DURATION = "ptsSend";
    static constexpr const char* TAG_PTS_FRAME_NUM = "frameNum";
    static constexpr const char* TAG_DISCONTINUITY = "discontinuity";
    static constexpr const char* TAG_STREAM_ID = "StreamID";

    VideoData::VideoData() :
        Message(uint8_t(VIDEO_OP_CODE::DATA))
    {
    }

    VideoData::VideoData(npts pts, npts originPts, npts ptsServerLatency, npts ptsEncoderLatency,
                         uint32_t compressedFrameSize, transport_common::VideoFrame::ViewType eViewType,
                         transport_common::VideoFrame::SubframeType eSubframeType,
                         npts ptsLastSendDuration, uint64_t uiFrameNum, bool discontinuity,
                         transport_common::StreamID streamID) :
        Message(uint8_t(VIDEO_OP_CODE::DATA)),
        m_originPts(originPts),
        m_ptsServerLatency(ptsServerLatency),
        m_pts(pts),
        m_CompressedFrameSize(compressedFrameSize),
        m_eViewType(eViewType),
        m_eSubframeType(eSubframeType),
        m_ptsEncoderLatency(ptsEncoderLatency),
        m_ptsLastSendDuration(ptsLastSendDuration),
        m_uiFrameNum(uiFrameNum),
        m_bDiscontinuity(discontinuity),
        m_streamID(streamID)
    {
        nlohmann::json root;
        root[TAG_PTS] = pts;
        root[TAG_PTS_SENSOR] = originPts;
        root[TAG_PTS_SERVER_LAT] = ptsServerLatency;
        root[TAG_PTS_ENCODER_LAT] = m_ptsEncoderLatency;
        root[TAG_COMP_FRAME_SIZE] = compressedFrameSize;
        root[TAG_COMP_FRAME_TYPE] = static_cast<uint32_t>(m_eViewType);
        root[TAG_COMP_ENCODED_FRAME_TYPE] = static_cast<int32_t>(m_eSubframeType);
        root[TAG_PTS_SEND_DURATION] = m_ptsLastSendDuration;
        root[TAG_PTS_FRAME_NUM] = static_cast<int64_t>(m_uiFrameNum);
        if (m_bDiscontinuity)
        {
            root[TAG_DISCONTINUITY] = m_bDiscontinuity;
        }
        if (streamID != transport_common::DEFAULT_STREAM)
        {
            root[TAG_STREAM_ID] = m_streamID;
        }
        m_Data += root.dump();
    }

    bool VideoData::FromJSON(const nlohmann::json& root)
    {
        bool result = true;

        if (root.contains(TAG_PTS_SENSOR))      root.at(TAG_PTS_SENSOR).get_to(m_originPts);
        if (root.contains(TAG_PTS_SERVER_LAT))   root.at(TAG_PTS_SERVER_LAT).get_to(m_ptsServerLatency);
        if (root.contains(TAG_PTS_ENCODER_LAT))  root.at(TAG_PTS_ENCODER_LAT).get_to(m_ptsEncoderLatency);
        if (root.contains(TAG_PTS))              root.at(TAG_PTS).get_to(m_pts);
        if (root.contains(TAG_COMP_FRAME_SIZE))  root.at(TAG_COMP_FRAME_SIZE).get_to(m_CompressedFrameSize);

        if (root.contains(TAG_COMP_FRAME_TYPE))
        {
            uint32_t viewType = root.at(TAG_COMP_FRAME_TYPE).get<uint32_t>();
            if (viewType <= static_cast<uint32_t>(transport_common::VideoFrame::ViewType::MONOSCOPIC))
                m_eViewType = static_cast<transport_common::VideoFrame::ViewType>(viewType);
            else
                result = false;
        }

        if (root.contains(TAG_COMP_ENCODED_FRAME_TYPE))
        {
            int32_t subframeType = root.at(TAG_COMP_ENCODED_FRAME_TYPE).get<int32_t>();
            if (subframeType >= -1 && subframeType <= static_cast<int32_t>(transport_common::VideoFrame::SubframeType::TRANSPARENCY))
                m_eSubframeType = static_cast<transport_common::VideoFrame::SubframeType>(subframeType);
            else
                result = false;
        }

        if (root.contains(TAG_PTS_SEND_DURATION)) root.at(TAG_PTS_SEND_DURATION).get_to(m_ptsLastSendDuration);
        if (root.contains(TAG_PTS_FRAME_NUM))      m_uiFrameNum = root.at(TAG_PTS_FRAME_NUM).get<uint64_t>();
        if (root.contains(TAG_DISCONTINUITY))      root.at(TAG_DISCONTINUITY).get_to(m_bDiscontinuity);

        if (root.contains(TAG_STREAM_ID))
            root.at(TAG_STREAM_ID).get_to(m_streamID);
        else
            m_streamID = transport_common::DEFAULT_STREAM;

        return result;
    }

    VideoForceUpdate::VideoForceUpdate() :
        Message(uint8_t(VIDEO_OP_CODE::FORCE_UPDATE)),
        m_videoStreamID(transport_common::DEFAULT_STREAM)
    {
    }

    VideoForceUpdate::VideoForceUpdate(transport_common::StreamID videoStreamID) :
        Message(uint8_t(VIDEO_OP_CODE::FORCE_UPDATE)),
        m_videoStreamID(videoStreamID)
    {
        if (videoStreamID != transport_common::DEFAULT_STREAM)
        {
            nlohmann::json root;
            root[TAG_STREAM_ID] = m_videoStreamID;
            m_Data += root.dump();
        }
    }

    bool VideoForceUpdate::FromJSON(const nlohmann::json& root)
    {
        if (root.contains(TAG_STREAM_ID))
            root.at(TAG_STREAM_ID).get_to(m_videoStreamID);
        else
            m_videoStreamID = transport_common::DEFAULT_STREAM;
        return true;
    }

} // namespace nsdk::transport_nimbus

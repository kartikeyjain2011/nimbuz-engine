/*
 * NimbusStream SDK — Video Data Message
 *
 * AMD reference: sdk/transports/transport-amd/messages/video/VideoData.h
 * Namespace: nsdk::transport_nimbus (AMD: ssdk::transport_amd)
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

#include "transports/transport-nimbus/messages/Message.h"
#include "transports/transport-common/Transport.h"

namespace nsdk::transport_nimbus
{
    class VideoData : public Message
    {
    public:
        VideoData();
        VideoData(npts pts, npts originPts, npts ptsServerLatency, npts ptsEncoderLatency,
                  uint32_t compressedFrameSize, transport_common::VideoFrame::ViewType eViewType,
                  transport_common::VideoFrame::SubframeType eSubframeType, npts ptsLastSendDuration,
                  uint64_t uiFrameNum, bool discontinuity,
                  transport_common::StreamID streamID = transport_common::DEFAULT_STREAM);

        virtual bool FromJSON(const nlohmann::json& root) override;

        inline npts GetOriginPts() const noexcept { return m_originPts; }
        inline npts GetServerLatency() const noexcept { return m_ptsServerLatency; }
        inline npts GetEncoderLatency() const noexcept { return m_ptsEncoderLatency; }
        inline npts GetPts() const noexcept { return m_pts; }
        inline size_t GetCompressedFrameSize() const noexcept { return m_CompressedFrameSize; }
        inline transport_common::VideoFrame::ViewType GetViewType() const noexcept { return m_eViewType; }
        inline transport_common::VideoFrame::SubframeType GetSubframeType() const noexcept { return m_eSubframeType; }
        inline npts GetLastSendDuration() const noexcept { return m_ptsLastSendDuration; }
        inline uint64_t GetFrameNum() const noexcept { return m_uiFrameNum; }
        inline bool GetDiscontinuity() const noexcept { return m_bDiscontinuity; }
        inline transport_common::StreamID GetStreamID() const noexcept { return m_streamID; }

    private:
        npts        m_originPts = 0;
        npts        m_ptsServerLatency = 0;
        npts        m_pts = 0;
        uint32_t    m_CompressedFrameSize = 0;
        transport_common::VideoFrame::ViewType      m_eViewType = transport_common::VideoFrame::ViewType::MONOSCOPIC;
        transport_common::VideoFrame::SubframeType   m_eSubframeType = transport_common::VideoFrame::SubframeType::UNKNOWN;
        npts        m_ptsEncoderLatency = 0;
        npts        m_ptsLastSendDuration = 0;
        uint64_t    m_uiFrameNum = 0;
        bool        m_bDiscontinuity = true;
        transport_common::StreamID m_streamID = transport_common::DEFAULT_STREAM;
    };

    class VideoForceUpdate : public Message
    {
    public:
        VideoForceUpdate();
        VideoForceUpdate(transport_common::StreamID videoStreamID);
        virtual bool FromJSON(const nlohmann::json& root) override;

        inline transport_common::StreamID GetStreamID() const noexcept { return m_videoStreamID; }

    private:
        transport_common::StreamID m_videoStreamID = transport_common::DEFAULT_STREAM;
    };

} // namespace nsdk::transport_nimbus

/*
 * NimbusStream SDK — Video Init Message (File #044 of 341)
 *
 * AMD reference: sdk/transports/transport-amd/messages/video/VideoInit.h
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * AMD's VideoInit.h defines:
 *   - VideoInit: codec init block message (SPS+PPS for H.264, VPS+SPS+PPS for HEVC)
 *     Fields: codecID, width, height, viewport, nonLinearScaling, bitDepth, ID, streamID
 *   - VideoInitAck: client acknowledgment of init block (id, ack bool, streamID)
 *   - VideoInitRequest: client request to resend init block (streamID)
 *
 * NimbusStream changes:
 *   - npts → npts, NRect → NRect
 *   - JSONParser → nlohmann/json (via Message base class)
 *   - Same wire format, same JSON tags for protocol compatibility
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

#include "../Message.h"
#include "../../../transport-common/Transport.h"
#include <string>

namespace nsdk::transport_nimbus
{
    class VideoInit : public Message
    {
    public:
        VideoInit();
        VideoInit(npts id, const char* codecID, int32_t width, int32_t height, NRect viewport,
                  bool bNonLinearScaling, int32_t bitDepth, transport_common::StreamID streamID);

        virtual bool FromJSON(const nlohmann::json& root) override;

        inline int32_t GetWidth() const noexcept { return m_iWidth; }
        inline int32_t GetHeight() const noexcept { return m_iHeight; }
        inline NRect GetViewport() const noexcept { return m_Viewport; }
        inline const std::string& GetCodecID() const noexcept { return m_CodecID; }
        inline bool GetNonLinearScaling() const noexcept { return m_bNonLinearScaling; }
        inline int32_t GetBitDepth() const noexcept { return m_iBitDepth; }
        inline npts GetID() const noexcept { return m_ID; }
        inline transport_common::StreamID GetStreamID() const noexcept { return m_streamID; }

    private:
        int32_t     m_iWidth = 0;
        int32_t     m_iHeight = 0;
        NRect       m_Viewport = {0, 0, 0, 0};
        std::string m_CodecID;
        bool        m_bNonLinearScaling = false;
        int32_t     m_iBitDepth = 8;
        npts        m_ID = 0;
        transport_common::StreamID m_streamID = transport_common::DEFAULT_STREAM;
    };

    class VideoInitAck : public Message
    {
    public:
        VideoInitAck();
        VideoInitAck(npts id, bool ack, transport_common::StreamID streamID);

        virtual bool FromJSON(const nlohmann::json& root) override;

        inline npts GetID() const noexcept { return m_ID; }
        inline bool GetAck() const noexcept { return m_Ack; }
        inline transport_common::StreamID GetStreamID() const noexcept { return m_streamID; }

    private:
        npts    m_ID = 0;
        bool    m_Ack = false;
        transport_common::StreamID m_streamID = transport_common::DEFAULT_STREAM;
    };

    class VideoInitRequest : public Message
    {
    public:
        VideoInitRequest();
        VideoInitRequest(transport_common::StreamID streamID);

        virtual bool FromJSON(const nlohmann::json& root) override;

        inline transport_common::StreamID GetStreamID() const noexcept { return m_streamID; }

    private:
        transport_common::StreamID m_streamID = transport_common::DEFAULT_STREAM;
    };

} // namespace nsdk::transport_nimbus

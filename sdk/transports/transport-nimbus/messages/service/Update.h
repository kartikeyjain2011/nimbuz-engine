/*
 * NimbusStream SDK — Dynamic Config Update Message
 *
 * AMD reference: sdk/transports/transport-amd/messages/service/Update.h
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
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
    class UpdateRequest : public Message
    {
    public:
        UpdateRequest();
        UpdateRequest(transport_common::StreamID streamID, float framerate);
        UpdateRequest(transport_common::StreamID streamID, int64_t bitrate);
        UpdateRequest(transport_common::StreamID streamID, float framerate, const NSize& resolution, int64_t bitrate);

        virtual bool FromJSON(const nlohmann::json& root) override;

        inline float GetFrameRate() const noexcept { return m_FrameRate; }
        inline NSize GetResolution() const noexcept { return m_Resolution; }
        inline int64_t GetBitrate() const noexcept { return m_Bitrate; }
        inline transport_common::StreamID GetStreamID() const noexcept { return m_StreamID; }

    private:
        float   m_FrameRate = 0.0f;
        NSize   m_Resolution = {0, 0};
        int64_t m_Bitrate = 0;
        transport_common::StreamID m_StreamID = transport_common::DEFAULT_STREAM;
    };

} // namespace nsdk::transport_nimbus

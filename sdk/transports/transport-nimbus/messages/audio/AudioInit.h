/*
 * NimbusStream SDK — Audio Init Message
 *
 * AMD reference: sdk/transports/transport-amd/messages/audio/AudioInit.h
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * NimbusStream changes:
 *   - amf::NAudioFormat → int32_t (NAudioFormat cast)
 *   - npts → npts
 *   - JSONParser → nlohmann/json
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
#include <string>

namespace nsdk::transport_nimbus
{
    class AudioInit : public Message
    {
    public:
        AudioInit();
        AudioInit(npts id, const char* codecID, int32_t format, int32_t sampleRate,
                  int32_t channels, int32_t layout, transport_common::StreamID streamID);

        virtual bool FromJSON(const nlohmann::json& root) override;

        inline int32_t GetSampleRate() const noexcept { return m_iSampleRate; }
        inline int32_t GetChannels() const noexcept { return m_iChannels; }
        inline int32_t GetChannelLayout() const noexcept { return m_iChannelLayout; }
        inline int32_t GetFormat() const noexcept { return m_iFormat; }
        inline const std::string& GetCodecID() const noexcept { return m_CodecID; }
        inline npts GetID() const noexcept { return m_ID; }
        inline transport_common::StreamID GetStreamID() const noexcept { return m_StreamID; }

    private:
        int32_t     m_iSampleRate = 44100;
        int32_t     m_iChannels = 2;
        int32_t     m_iChannelLayout = 3;
        int32_t     m_iFormat = 0;
        std::string m_CodecID;
        npts        m_ID = 0;
        transport_common::StreamID m_StreamID = transport_common::DEFAULT_STREAM;
    };

    class AudioInitAck : public Message
    {
    public:
        AudioInitAck();
        AudioInitAck(npts id, bool ack, transport_common::StreamID streamID);

        virtual bool FromJSON(const nlohmann::json& root) override;

        inline npts GetID() const noexcept { return m_ID; }
        inline bool GetAck() const noexcept { return m_Ack; }
        inline transport_common::StreamID GetStreamID() const noexcept { return m_StreamID; }

    private:
        npts    m_ID = 0;
        bool    m_Ack = false;
        transport_common::StreamID m_StreamID = transport_common::DEFAULT_STREAM;
    };

    class AudioInitRequest : public Message
    {
    public:
        AudioInitRequest();
        AudioInitRequest(transport_common::StreamID streamID);

        virtual bool FromJSON(const nlohmann::json& root) override;

        inline transport_common::StreamID GetStreamID() const noexcept { return m_StreamID; }

    private:
        transport_common::StreamID m_StreamID = transport_common::DEFAULT_STREAM;
    };

} // namespace nsdk::transport_nimbus

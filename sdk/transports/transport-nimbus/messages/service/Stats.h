/*
 * NimbusStream SDK — Statistics Exchange Messages
 *
 * AMD reference: sdk/transports/transport-amd/messages/service/Stats.h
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
    class Statistics : public Message
    {
    public:
        Statistics();
        Statistics(transport_common::StreamID streamID, float full, float client, float server,
                   float encoder, float network, float decoder, float encryption, float decryption,
                   int32_t decoderQueue, float avDesync, float fpsRx);
        Statistics(transport_common::StreamID streamID, int32_t decoderQueue, float fpsRx, float full);

        virtual bool FromJSON(const nlohmann::json& root) override;

        inline float GetFull() const noexcept { return m_Full; }
        inline float GetClient() const noexcept { return m_Client; }
        inline float GetServer() const noexcept { return m_Server; }
        inline float GetEncoder() const noexcept { return m_Encoder; }
        inline float GetDecoder() const noexcept { return m_Decoder; }
        inline float GetNetwork() const noexcept { return m_Network; }
        inline int32_t GetDecoderQueueDepth() const noexcept { return m_DecoderQueue; }
        inline float GetEncryptionLatency() const noexcept { return m_EncrLatency; }
        inline float GetDecryptionLatency() const noexcept { return m_DecrLatency; }
        inline float GetAVDesync() const noexcept { return m_AVDesync; }
        inline float GetFpsRx() const noexcept { return m_FpsRx; }
        inline transport_common::StreamID GetStreamID() const noexcept { return m_StreamID; }

    private:
        float   m_Full = 0, m_Client = 0, m_Server = 0, m_Encoder = 0;
        float   m_Network = 0, m_Decoder = 0;
        int32_t m_DecoderQueue = 0;
        float   m_EncrLatency = 0, m_DecrLatency = 0, m_AVDesync = 0, m_FpsRx = 0;
        transport_common::StreamID m_StreamID = transport_common::DEFAULT_STREAM;
    };

    class ServerStat : public Message
    {
    public:
        ServerStat();
        ServerStat(transport_common::StreamID streamID, int32_t gpuClk, int32_t gpuUsage,
                   int32_t gpuTemp, int32_t cpuClk, int32_t cpuTemp);

        virtual bool FromJSON(const nlohmann::json& root) override;

        inline int32_t GetGpuClk() const noexcept { return m_gpuClk; }
        inline int32_t GetGpuUsage() const noexcept { return m_gpuUsage; }
        inline int32_t GetGpuTemp() const noexcept { return m_gpuTemp; }
        inline int32_t GetCpuClk() const noexcept { return m_cpuClk; }
        inline int32_t GetCpuTemp() const noexcept { return m_cpuTemp; }
        inline transport_common::StreamID GetStreamID() const noexcept { return m_StreamID; }

    private:
        int32_t m_gpuClk = 0, m_gpuUsage = 0, m_gpuTemp = 0, m_cpuClk = 0, m_cpuTemp = 0;
        transport_common::StreamID m_StreamID = transport_common::DEFAULT_STREAM;
    };

} // namespace nsdk::transport_nimbus

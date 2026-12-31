/*
 * NimbusStream SDK — Client Stats Manager
 *
 * AMD ref: sdk/util/stats/ClientStatsManager.h (ssdk::util::ClientStatsManager)
 * Namespace: nsdk::util
 *
 * Collects latency, framerate, decode time, and AV sync statistics
 * on the client side. Periodically sends a stats snapshot to the server
 * via the transport layer for QoS adaptation.
 *
 * AMD pattern:
 *   - Tracks value histories (rolling averages) for each metric
 *   - Decoder queue depth tracking via increment/decrement with timestamps
 *   - Periodic SendStatistics() via transport->SendStats()
 *   - StatsSnapshotImpl implements ClientTransport::StatsSnapshot
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "transports/transport-common/ClientTransport.h"

#include <mutex>
#include <map>
#include <memory>
#include <atomic>
#include <chrono>
#include <deque>

namespace nsdk::util
{
    class ClientStatsManager
    {
    public:
        typedef std::shared_ptr<ClientStatsManager> Ptr;

        // ── StatsSnapshotImpl — concrete stats for transport ─────────────

        class StatsSnapshotImpl : public transport_common::ClientTransport::StatsSnapshot
        {
        public:
            StatsSnapshotImpl(float fullLatency, float clientLatency, float serverLatency,
                              float encoderLatency, float networkLatency, float decoderLatency,
                              float decryptLatency, int32_t decoderQueueDepth,
                              float avDesync, float framerate)
                : m_FullLatency(fullLatency)
                , m_ClientLatency(clientLatency)
                , m_ServerLatency(serverLatency)
                , m_EncoderLatency(encoderLatency)
                , m_NetworkLatency(networkLatency)
                , m_DecoderLatency(decoderLatency)
                , m_DecryptLatency(decryptLatency)
                , m_DecoderQueueDepth(decoderQueueDepth)
                , m_AVDesync(avDesync)
                , m_Framerate(framerate)
            {}

            npts    GetFullLatency() const override     { return static_cast<npts>(m_FullLatency * 10000.0f); }
            npts    GetClientLatency() const override   { return static_cast<npts>(m_ClientLatency * 10000.0f); }
            npts    GetServerLatency() const override   { return static_cast<npts>(m_ServerLatency * 10000.0f); }
            npts    GetEncoderLatency() const override  { return static_cast<npts>(m_EncoderLatency * 10000.0f); }
            npts    GetNetworkLatency() const override  { return static_cast<npts>(m_NetworkLatency * 10000.0f); }
            npts    GetDecoderLatency() const override  { return static_cast<npts>(m_DecoderLatency * 10000.0f); }
            npts    GetDecryptLatency() const { return static_cast<npts>(m_DecryptLatency * 10000.0f); }
            uint32_t GetDecoderQueueDepth() const override { return static_cast<uint32_t>(m_DecoderQueueDepth); }
            npts    GetAVDesync() const override        { return static_cast<npts>(m_AVDesync * 10000.0f); }
            float   GetFramerate() const override       { return m_Framerate; }

        private:
            float   m_FullLatency;
            float   m_ClientLatency;
            float   m_ServerLatency;
            float   m_EncoderLatency;
            float   m_NetworkLatency;
            float   m_DecoderLatency;
            float   m_DecryptLatency;
            int32_t m_DecoderQueueDepth;
            float   m_AVDesync;
            float   m_Framerate;
        };

    public:
        ClientStatsManager();
        ~ClientStatsManager() = default;

        ClientStatsManager(const ClientStatsManager&) = delete;
        ClientStatsManager& operator=(const ClientStatsManager&) = delete;

        void SetTransport(transport_common::ClientTransport* transport);
        void Init();
        void Clear();

        // ── Metric updates (called by pipeline components) ───────────────

        void IncrementDecoderQueueDepth(npts pts);
        void DecrementDecoderQueueDepth(npts pts);
        void UpdateFullLatencyAndFramerate(npts fullLatencyPts);
        void UpdateClientLatency(npts clientLatencyPts);
        void UpdateServerLatency(npts serverLatencyPts);
        void UpdateEncoderLatency(npts encoderLatencyPts);
        void UpdateDecoderLatency(npts decoderLatencyPts);
        void UpdateAudioStatistics(npts avDesync);
        void UpdateDecryptStatistics(npts decrypt);

        // ── Send stats to server ─────────────────────────────────────────

        void SendStatistics();

    private:
        // Rolling average helper
        class ValueAverage
        {
        public:
            void Add(float value);
            float GetAverage() const;
            void Clear();
        private:
            std::deque<float>   m_Values;
            static constexpr size_t MAX_HISTORY = 60;
        };

        mutable std::recursive_mutex                          m_Guard;
        transport_common::ClientTransport*          m_Transport = nullptr;

        ValueAverage    m_FullLatencyHistory;
        ValueAverage    m_ClientLatencyHistory;
        ValueAverage    m_ServerLatencyHistory;
        ValueAverage    m_EncoderLatencyHistory;
        ValueAverage    m_DecoderLatencyHistory;
        ValueAverage    m_DecryptHistory;
        ValueAverage    m_AVDesyncHistory;
        ValueAverage    m_FrameDurationHistory;

        std::map<npts, npts>    m_DecoderQueueTimes;

        npts    m_LastFrameTime     = 0;
        npts    m_LastSendStatsTime = 0;

        using Clock = std::chrono::steady_clock;
        Clock::time_point m_StartTime;
    };

} // namespace nsdk::util

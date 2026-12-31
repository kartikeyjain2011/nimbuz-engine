/*
 * NimbusStream SDK — Per-Client Aggregate Stats
 * AMD ref: sdk/util/stats/ (client quality metrics)
 * Namespace: nsdk::util
 *
 * Aggregates per-component stats into a client-level quality score.
 * Tracks connection health, streaming quality, and user experience
 * metrics for each connected client session.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "ComponentStats.h"

#include <string>
#include <cstdint>
#include <mutex>
#include <memory>
#include <vector>
#include <chrono>

namespace nsdk::util
{
    class ClientStats
    {
    public:
        typedef std::shared_ptr<ClientStats> Ptr;

        struct QualityScore
        {
            double      overall         = 100.0;    // 0-100 composite score
            double      videoQuality    = 100.0;    // Video stream quality
            double      audioQuality    = 100.0;    // Audio stream quality
            double      inputLatency    = 100.0;    // Input responsiveness
            double      networkHealth   = 100.0;    // Network stability
        };

        struct ClientSnapshot
        {
            std::string clientId;
            std::string remoteAddress;
            double      sessionDurationSec  = 0.0;
            double      videoFps            = 0.0;
            double      videoBitrateBps     = 0.0;
            double      audioFps            = 0.0;
            double      audioBitrateBps     = 0.0;
            double      rttMs               = 0.0;
            double      packetLossRate      = 0.0;
            double      jitterMs            = 0.0;
            double      encodeLatencyMs     = 0.0;
            double      decodeLatencyMs     = 0.0;
            double      totalLatencyMs      = 0.0;
            uint64_t    totalFramesSent     = 0;
            uint64_t    totalFramesDropped  = 0;
            uint64_t    idrRequestCount     = 0;
            QualityScore quality;
        };

        explicit ClientStats(const std::string& clientId);
        ~ClientStats();

        // ── Component registration ───────────────────────────────────────

        void SetVideoStats(ComponentStats::Ptr stats);
        void SetAudioStats(ComponentStats::Ptr stats);
        void SetInputStats(ComponentStats::Ptr stats);

        // ── Network metrics ──────────────────────────────────────────────

        void UpdateRtt(double rttMs);
        void UpdatePacketLoss(double lossRate);
        void UpdateJitter(double jitterMs);
        void RecordIDRRequest();

        // ── Session info ─────────────────────────────────────────────────

        void SetRemoteAddress(const std::string& address);

        // ── Queries ──────────────────────────────────────────────────────

        ClientSnapshot GetSnapshot() const;
        QualityScore GetQualityScore() const;
        const std::string& GetClientId() const { return m_ClientId; }

    private:
        QualityScore CalculateQuality(const ClientSnapshot& snap) const;

        std::string             m_ClientId;
        std::string             m_RemoteAddress;
        ComponentStats::Ptr     m_VideoStats;
        ComponentStats::Ptr     m_AudioStats;
        ComponentStats::Ptr     m_InputStats;

        double                  m_RttMs         = 0.0;
        double                  m_PacketLoss    = 0.0;
        double                  m_JitterMs      = 0.0;
        uint64_t                m_IDRRequests   = 0;

        using Clock = std::chrono::steady_clock;
        Clock::time_point       m_SessionStart;

        mutable std::recursive_mutex      m_Guard;
    };

} // namespace nsdk::util

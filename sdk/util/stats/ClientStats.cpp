/*
 * NimbusStream SDK — Per-Client Aggregate Stats (Implementation)
 * Namespace: nsdk::util
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "ClientStats.h"

#include <algorithm>

namespace nsdk::util
{
    ClientStats::ClientStats(const std::string& clientId)
        : m_ClientId(clientId)
        , m_SessionStart(Clock::now())
    {
    }

    ClientStats::~ClientStats() = default;

    void ClientStats::SetVideoStats(ComponentStats::Ptr stats)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_VideoStats = std::move(stats);
    }

    void ClientStats::SetAudioStats(ComponentStats::Ptr stats)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_AudioStats = std::move(stats);
    }

    void ClientStats::SetInputStats(ComponentStats::Ptr stats)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_InputStats = std::move(stats);
    }

    void ClientStats::UpdateRtt(double rttMs)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        // Exponential moving average
        m_RttMs = m_RttMs * 0.875 + rttMs * 0.125;
    }

    void ClientStats::UpdatePacketLoss(double lossRate)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_PacketLoss = m_PacketLoss * 0.9 + lossRate * 0.1;
    }

    void ClientStats::UpdateJitter(double jitterMs)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_JitterMs = m_JitterMs * 0.875 + jitterMs * 0.125;
    }

    void ClientStats::RecordIDRRequest()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_IDRRequests++;
    }

    void ClientStats::SetRemoteAddress(const std::string& address)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_RemoteAddress = address;
    }

    ClientStats::ClientSnapshot ClientStats::GetSnapshot() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        ClientSnapshot snap;
        snap.clientId = m_ClientId;
        snap.remoteAddress = m_RemoteAddress;
        snap.sessionDurationSec = std::chrono::duration<double>(
            Clock::now() - m_SessionStart).count();

        if (m_VideoStats)
        {
            auto vs = m_VideoStats->GetSnapshot();
            snap.videoFps = vs.fps;
            snap.videoBitrateBps = vs.bitrateBps;
            snap.totalFramesSent = vs.totalFrames;
            snap.totalFramesDropped = vs.droppedFrames;
            snap.encodeLatencyMs = vs.avgLatencyMs;
        }

        if (m_AudioStats)
        {
            auto as = m_AudioStats->GetSnapshot();
            snap.audioFps = as.fps;
            snap.audioBitrateBps = as.bitrateBps;
        }

        if (m_InputStats)
        {
            auto is = m_InputStats->GetSnapshot();
            snap.totalLatencyMs = is.avgLatencyMs;
        }

        snap.rttMs = m_RttMs;
        snap.packetLossRate = m_PacketLoss;
        snap.jitterMs = m_JitterMs;
        snap.idrRequestCount = m_IDRRequests;

        snap.quality = CalculateQuality(snap);
        return snap;
    }

    ClientStats::QualityScore ClientStats::GetQualityScore() const
    {
        auto snap = GetSnapshot();
        return snap.quality;
    }

    ClientStats::QualityScore ClientStats::CalculateQuality(const ClientSnapshot& snap) const
    {
        QualityScore q;

        // Video quality: penalize low FPS and high drop rate
        q.videoQuality = 100.0;
        if (snap.videoFps < 30.0 && snap.videoFps > 0.0)
        {
            q.videoQuality -= (30.0 - snap.videoFps) * 2.0;
        }
        if (snap.totalFramesSent > 0)
        {
            double dropRate = static_cast<double>(snap.totalFramesDropped) /
                              static_cast<double>(snap.totalFramesSent);
            q.videoQuality -= dropRate * 100.0;
        }
        q.videoQuality = std::max(0.0, q.videoQuality);

        // Audio quality: penalize packet loss
        q.audioQuality = 100.0 - snap.packetLossRate * 200.0;
        q.audioQuality = std::max(0.0, q.audioQuality);

        // Input latency: penalize high RTT
        q.inputLatency = 100.0;
        if (snap.rttMs > 20.0)
        {
            q.inputLatency -= (snap.rttMs - 20.0) * 0.5;
        }
        q.inputLatency = std::max(0.0, q.inputLatency);

        // Network health: penalize loss, jitter, high RTT
        q.networkHealth = 100.0;
        q.networkHealth -= snap.packetLossRate * 300.0;
        q.networkHealth -= snap.jitterMs * 0.5;
        if (snap.rttMs > 50.0)
        {
            q.networkHealth -= (snap.rttMs - 50.0) * 0.3;
        }
        q.networkHealth = std::max(0.0, q.networkHealth);

        // Overall: weighted average
        q.overall = q.videoQuality * 0.35 + q.audioQuality * 0.15 +
                    q.inputLatency * 0.25 + q.networkHealth * 0.25;
        q.overall = std::max(0.0, std::min(100.0, q.overall));

        return q;
    }

} // namespace nsdk::util

/*
 * NimbusStream SDK — Network Bandwidth Estimator (Implementation)
 * Namespace: nsdk::util
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "BandwidthEstimator.h"

#include <algorithm>
#include <numeric>

namespace nsdk::util
{
    static int64_t NowUs()
    {
        auto now = std::chrono::steady_clock::now();
        return std::chrono::duration_cast<std::chrono::microseconds>(
            now.time_since_epoch()).count();
    }

    BandwidthEstimator::BandwidthEstimator() = default;
    BandwidthEstimator::~BandwidthEstimator() = default;

    void BandwidthEstimator::Init(const Config& config)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Config = config;
        Reset();
    }

    void BandwidthEstimator::Reset()
    {
        m_Packets.clear();
        m_EstimateBps = 0;
        m_SmoothedBps = 0.0;
        m_LossRate = 0.0;
        m_AvgRttMs = 0.0;
        m_TotalSent = 0;
        m_TotalAcked = 0;
        m_TotalLost = 0;
    }

    void BandwidthEstimator::OnPacketSent(uint32_t seqNum, size_t sizeBytes, int64_t sendTimeUs)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        PacketRecord rec;
        rec.seqNum = seqNum;
        rec.sizeBytes = sizeBytes;
        rec.sendTimeUs = sendTimeUs;
        rec.recvTimeUs = 0;
        rec.acked = false;
        rec.lost = false;

        m_Packets.push_back(rec);
        m_TotalSent++;

        // Prune old packets outside the estimation window
        int64_t cutoff = sendTimeUs - m_Config.windowUs * 2;
        while (!m_Packets.empty() && m_Packets.front().sendTimeUs < cutoff)
        {
            m_Packets.pop_front();
        }
    }

    void BandwidthEstimator::OnPacketAcked(uint32_t seqNum, int64_t recvTimeUs)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        for (auto& pkt : m_Packets)
        {
            if (pkt.seqNum == seqNum && !pkt.acked)
            {
                pkt.acked = true;
                pkt.recvTimeUs = recvTimeUs;
                m_TotalAcked++;
                break;
            }
        }

        UpdateEstimate();
    }

    void BandwidthEstimator::OnPacketLost(uint32_t seqNum)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        for (auto& pkt : m_Packets)
        {
            if (pkt.seqNum == seqNum && !pkt.lost)
            {
                pkt.lost = true;
                m_TotalLost++;
                break;
            }
        }

        UpdateEstimate();
    }

    void BandwidthEstimator::OnRttMeasurement(double rttMs)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        // Exponential moving average
        if (m_AvgRttMs == 0.0)
        {
            m_AvgRttMs = rttMs;
        }
        else
        {
            m_AvgRttMs = m_AvgRttMs * 0.875 + rttMs * 0.125;
        }
    }

    void BandwidthEstimator::UpdateEstimate()
    {
        // Calculate bandwidth from acked packets in the window
        int64_t nowUs = NowUs();
        int64_t windowStart = nowUs - m_Config.windowUs;

        size_t ackedBytes = 0;
        size_t totalInWindow = 0;
        size_t lostInWindow = 0;
        int64_t earliestAck = nowUs;
        int64_t latestAck = 0;

        for (const auto& pkt : m_Packets)
        {
            if (pkt.sendTimeUs < windowStart) continue;
            totalInWindow++;

            if (pkt.acked)
            {
                ackedBytes += pkt.sizeBytes;
                if (pkt.recvTimeUs < earliestAck) earliestAck = pkt.recvTimeUs;
                if (pkt.recvTimeUs > latestAck) latestAck = pkt.recvTimeUs;
            }
            if (pkt.lost)
            {
                lostInWindow++;
            }
        }

        // Bandwidth = bytes acked / time span
        int64_t timeSpanUs = latestAck - earliestAck;
        if (timeSpanUs > 0 && ackedBytes > 0)
        {
            m_EstimateBps = static_cast<int64_t>(
                (static_cast<double>(ackedBytes) * 8.0 * 1'000'000.0) /
                static_cast<double>(timeSpanUs));
        }

        // Clamp
        m_EstimateBps = std::max(m_EstimateBps, m_Config.minBandwidthBps);
        m_EstimateBps = std::min(m_EstimateBps, m_Config.maxBandwidthBps);

        // Smooth
        if (m_SmoothedBps == 0.0)
        {
            m_SmoothedBps = static_cast<double>(m_EstimateBps);
        }
        else
        {
            m_SmoothedBps = m_SmoothedBps * m_Config.smoothingFactor +
                            static_cast<double>(m_EstimateBps) * (1.0 - m_Config.smoothingFactor);
        }

        // Loss rate
        if (totalInWindow > 0)
        {
            m_LossRate = static_cast<double>(lostInWindow) / static_cast<double>(totalInWindow);
        }
    }

    BandwidthEstimator::Estimate BandwidthEstimator::GetEstimate() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        Estimate est;
        est.bandwidthBps = m_EstimateBps;
        est.smoothedBps = static_cast<int64_t>(m_SmoothedBps);
        est.lossRate = m_LossRate;
        est.avgRttMs = m_AvgRttMs;
        est.timestampUs = NowUs();
        return est;
    }

    int64_t BandwidthEstimator::GetBandwidthBps() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return static_cast<int64_t>(m_SmoothedBps);
    }

} // namespace nsdk::util

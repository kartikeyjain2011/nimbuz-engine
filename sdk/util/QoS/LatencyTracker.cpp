/*
 * NimbusStream SDK — End-to-End Latency Tracker (Implementation)
 * Namespace: nsdk::util
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "LatencyTracker.h"

#include <algorithm>

namespace nsdk::util
{
    static int64_t NowUs()
    {
        auto now = std::chrono::steady_clock::now();
        return std::chrono::duration_cast<std::chrono::microseconds>(
            now.time_since_epoch()).count();
    }

    LatencyTracker::LatencyTracker() = default;
    LatencyTracker::~LatencyTracker() = default;

    void LatencyTracker::Reset()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_ActiveFrames.clear();
        for (auto& s : m_Stats) s = {};
        m_RttSum = 0.0;
        m_RttCount = 0;
    }

    int LatencyTracker::StageToIndex(Stage stage)
    {
        return static_cast<int>(stage);
    }

    void LatencyTracker::BeginStage(uint64_t frameId, Stage stage)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_ActiveFrames[frameId].stageStartUs[StageToIndex(stage)] = NowUs();
    }

    void LatencyTracker::EndStage(uint64_t frameId, Stage stage)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        auto frameIt = m_ActiveFrames.find(frameId);
        if (frameIt == m_ActiveFrames.end()) return;

        int idx = StageToIndex(stage);
        auto startIt = frameIt->second.stageStartUs.find(idx);
        if (startIt == frameIt->second.stageStartUs.end()) return;

        int64_t durationUs = NowUs() - startIt->second;
        double durationMs = static_cast<double>(durationUs) / 1000.0;

        auto& stats = m_Stats[idx];
        stats.sum += durationMs;
        stats.max = std::max(stats.max, durationMs);
        stats.min = std::min(stats.min, durationMs);
        stats.count++;

        // Clean up the start timestamp
        frameIt->second.stageStartUs.erase(startIt);

        // If this was the PRESENT stage, also compute TOTAL
        if (stage == Stage::PRESENT)
        {
            // Remove the frame from active tracking
            m_ActiveFrames.erase(frameIt);
        }

        // Prune stale frames (older than 1000 entries)
        while (m_ActiveFrames.size() > 1000)
        {
            m_ActiveFrames.erase(m_ActiveFrames.begin());
        }
    }

    void LatencyTracker::RecordStage(Stage stage, int64_t durationUs)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        double durationMs = static_cast<double>(durationUs) / 1000.0;
        int idx = StageToIndex(stage);

        auto& stats = m_Stats[idx];
        stats.sum += durationMs;
        stats.max = std::max(stats.max, durationMs);
        stats.min = std::min(stats.min, durationMs);
        stats.count++;
    }

    void LatencyTracker::RecordRtt(double rttMs)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_RttSum += rttMs;
        m_RttCount++;
    }

    LatencyTracker::LatencySnapshot LatencyTracker::GetSnapshot() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        LatencySnapshot snap;

        auto avg = [](const StageStats& s) -> double {
            return (s.count > 0) ? s.sum / static_cast<double>(s.count) : 0.0;
        };

        snap.captureMs = avg(m_Stats[StageToIndex(Stage::CAPTURE)]);
        snap.encodeMs = avg(m_Stats[StageToIndex(Stage::ENCODE)]);
        snap.networkMs = avg(m_Stats[StageToIndex(Stage::NETWORK_SEND)]) +
                         avg(m_Stats[StageToIndex(Stage::NETWORK_RECV)]);
        snap.decodeMs = avg(m_Stats[StageToIndex(Stage::DECODE)]);
        snap.presentMs = avg(m_Stats[StageToIndex(Stage::PRESENT)]);

        // Total from the TOTAL stage, or sum of individual stages
        double totalStage = avg(m_Stats[StageToIndex(Stage::TOTAL)]);
        if (totalStage > 0.0)
        {
            snap.totalMs = totalStage;
        }
        else
        {
            snap.totalMs = snap.captureMs + snap.encodeMs + snap.networkMs +
                           snap.decodeMs + snap.presentMs;
        }

        snap.rttMs = (m_RttCount > 0) ? m_RttSum / static_cast<double>(m_RttCount) : 0.0;
        snap.sampleCount = m_Stats[StageToIndex(Stage::ENCODE)].count;

        return snap;
    }

    double LatencyTracker::GetStageLatencyMs(Stage stage) const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        const auto& s = m_Stats[StageToIndex(stage)];
        return (s.count > 0) ? s.sum / static_cast<double>(s.count) : 0.0;
    }

    double LatencyTracker::GetRttMs() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return (m_RttCount > 0) ? m_RttSum / static_cast<double>(m_RttCount) : 0.0;
    }

    double LatencyTracker::GetTotalLatencyMs() const
    {
        auto snap = GetSnapshot();
        return snap.totalMs;
    }

} // namespace nsdk::util

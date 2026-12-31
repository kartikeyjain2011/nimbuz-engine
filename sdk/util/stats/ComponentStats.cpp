/*
 * NimbusStream SDK — Per-Component Stats Collector (Implementation)
 * Namespace: nsdk::util
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "ComponentStats.h"

#include <algorithm>

namespace nsdk::util
{
    ComponentStats::ComponentStats(const std::string& name)
        : m_Name(name)
        , m_StartTime(Clock::now())
        , m_LastFPSTime(Clock::now())
    {
    }

    ComponentStats::~ComponentStats() = default;

    void ComponentStats::RecordFrame(double latencyMs, uint64_t sizeBytes)
    {
        m_TotalFrames.fetch_add(1);
        m_TotalBytes.fetch_add(sizeBytes);

        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        // Latency tracking
        m_LatencySum += latencyMs;
        m_LatencyCount++;
        m_MaxLatency = std::max(m_MaxLatency, latencyMs);
        m_MinLatency = std::min(m_MinLatency, latencyMs);

        // FPS calculation (sliding window over 1 second)
        m_FPSFrameCount++;
        auto now = Clock::now();
        double elapsed = std::chrono::duration<double>(now - m_LastFPSTime).count();

        if (elapsed >= 1.0)
        {
            m_CurrentFPS = static_cast<double>(m_FPSFrameCount) / elapsed;
            m_FPSFrameCount = 0;
            m_LastFPSTime = now;
        }
    }

    void ComponentStats::RecordDroppedFrame()
    {
        m_DroppedFrames.fetch_add(1);
    }

    void ComponentStats::Reset()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        m_TotalFrames.store(0);
        m_DroppedFrames.store(0);
        m_TotalBytes.store(0);
        m_LatencySum = 0.0;
        m_MaxLatency = 0.0;
        m_MinLatency = 1e9;
        m_LatencyCount = 0;
        m_FPSFrameCount = 0;
        m_CurrentFPS = 0.0;
        m_StartTime = Clock::now();
        m_LastFPSTime = Clock::now();
    }

    ComponentStats::Snapshot ComponentStats::GetSnapshot() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        Snapshot snap;
        snap.componentName = m_Name;
        snap.totalFrames = m_TotalFrames.load();
        snap.droppedFrames = m_DroppedFrames.load();
        snap.totalBytes = m_TotalBytes.load();

        // FPS: use current value if recent, otherwise decay to 0
        auto now = Clock::now();
        double timeSinceLastFPS = std::chrono::duration<double>(now - m_LastFPSTime).count();
        if (timeSinceLastFPS < 3.0)
        {
            snap.fps = m_CurrentFPS;
        }
        else
        {
            // No frames for 3+ seconds — FPS is effectively 0
            snap.fps = 0.0;
        }

        if (m_LatencyCount > 0)
        {
            snap.avgLatencyMs = m_LatencySum / static_cast<double>(m_LatencyCount);
            snap.maxLatencyMs = m_MaxLatency;
            snap.minLatencyMs = (m_MinLatency < 1e9) ? m_MinLatency : 0.0;
        }

        snap.uptimeSeconds = std::chrono::duration<double>(now - m_StartTime).count();

        if (snap.uptimeSeconds > 0.0)
        {
            snap.bitrateBps = (static_cast<double>(snap.totalBytes) * 8.0) / snap.uptimeSeconds;
        }

        return snap;
    }

} // namespace nsdk::util

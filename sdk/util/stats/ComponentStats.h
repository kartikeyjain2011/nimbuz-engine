/*
 * NimbusStream SDK — Per-Component Stats Collector
 * AMD ref: sdk/util/stats/ (ssdk::util::QoS stats)
 * Namespace: nsdk::util
 *
 * Collects per-component performance metrics: FPS, bitrate, latency,
 * frame counts. Each pipeline component (capture, encode, decode,
 * present) has its own ComponentStats instance.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <string>
#include <cstdint>
#include <chrono>
#include <mutex>
#include <atomic>
#include <memory>

namespace nsdk::util
{
    class ComponentStats
    {
    public:
        typedef std::shared_ptr<ComponentStats> Ptr;

        struct Snapshot
        {
            std::string componentName;
            double      fps             = 0.0;
            double      avgLatencyMs    = 0.0;
            double      maxLatencyMs    = 0.0;
            double      minLatencyMs    = 0.0;
            uint64_t    totalFrames     = 0;
            uint64_t    droppedFrames   = 0;
            uint64_t    totalBytes      = 0;
            double      bitrateBps      = 0.0;
            double      uptimeSeconds   = 0.0;
        };

        explicit ComponentStats(const std::string& name);
        ~ComponentStats();

        // ── Recording ────────────────────────────────────────────────────────

        /// Record a frame processed with its latency and size.
        void RecordFrame(double latencyMs, uint64_t sizeBytes = 0);

        /// Record a dropped frame.
        void RecordDroppedFrame();

        /// Reset all counters.
        void Reset();

        // ── Queries ──────────────────────────────────────────────────────────

        /// Get a snapshot of current stats.
        Snapshot GetSnapshot() const;

        /// Get the component name.
        const std::string& GetName() const noexcept { return m_Name; }

    private:
        std::string     m_Name;

        // Counters
        std::atomic<uint64_t> m_TotalFrames{0};
        std::atomic<uint64_t> m_DroppedFrames{0};
        std::atomic<uint64_t> m_TotalBytes{0};

        // Latency tracking (protected by mutex)
        double          m_LatencySum    = 0.0;
        double          m_MaxLatency    = 0.0;
        double          m_MinLatency    = 1e9;
        uint64_t        m_LatencyCount  = 0;

        // FPS calculation
        using Clock = std::chrono::steady_clock;
        Clock::time_point m_StartTime;
        Clock::time_point m_LastFPSTime;
        uint64_t        m_FPSFrameCount = 0;
        double          m_CurrentFPS    = 0.0;

        mutable std::recursive_mutex m_Guard;
    };

} // namespace nsdk::util

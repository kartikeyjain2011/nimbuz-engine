/*
 * NimbusStream SDK — End-to-End Latency Tracker
 * AMD ref: sdk/util/QoS/ (latency measurement)
 * Namespace: nsdk::util
 *
 * Measures capture-to-display latency across the pipeline.
 * Tracks per-stage latency (capture, encode, network, decode, present)
 * and total end-to-end latency with RTT measurement.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>
#include <string>
#include <mutex>
#include <memory>
#include <unordered_map>
#include <chrono>

namespace nsdk::util
{
    class LatencyTracker
    {
    public:
        typedef std::shared_ptr<LatencyTracker> Ptr;

        /// Pipeline stages for latency measurement.
        enum class Stage
        {
            CAPTURE,
            ENCODE,
            NETWORK_SEND,
            NETWORK_RECV,
            DECODE,
            PRESENT,
            TOTAL
        };

        struct LatencySnapshot
        {
            double captureMs    = 0.0;
            double encodeMs     = 0.0;
            double networkMs    = 0.0;
            double decodeMs     = 0.0;
            double presentMs    = 0.0;
            double totalMs      = 0.0;
            double rttMs        = 0.0;
            uint64_t sampleCount = 0;
        };

        LatencyTracker();
        ~LatencyTracker();

        void Reset();

        // ── Per-frame tracking ───────────────────────────────────────────

        /// Mark the start of a pipeline stage for a frame.
        void BeginStage(uint64_t frameId, Stage stage);

        /// Mark the end of a pipeline stage for a frame.
        void EndStage(uint64_t frameId, Stage stage);

        /// Record a complete stage duration directly (in microseconds).
        void RecordStage(Stage stage, int64_t durationUs);

        /// Record an RTT measurement (in milliseconds).
        void RecordRtt(double rttMs);

        // ── Queries ──────────────────────────────────────────────────────

        /// Get the average latency snapshot.
        LatencySnapshot GetSnapshot() const;

        /// Get the average latency for a specific stage (in ms).
        double GetStageLatencyMs(Stage stage) const;

        /// Get the average RTT (in ms).
        double GetRttMs() const;

        /// Get the total end-to-end latency (in ms).
        double GetTotalLatencyMs() const;

    private:
        struct StageStats
        {
            double      sum         = 0.0;
            double      max         = 0.0;
            double      min         = 1e9;
            uint64_t    count       = 0;
        };

        struct FrameTimestamps
        {
            std::unordered_map<int, int64_t> stageStartUs;
        };

        static int StageToIndex(Stage stage);

        mutable std::recursive_mutex                          m_Guard;
        std::unordered_map<uint64_t, FrameTimestamps> m_ActiveFrames;
        StageStats                                  m_Stats[7]; // One per Stage
        double                                      m_RttSum = 0.0;
        uint64_t                                    m_RttCount = 0;
    };

} // namespace nsdk::util

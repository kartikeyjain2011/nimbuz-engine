/*
 * NimbusStream SDK — Audio-Video Synchronizer
 *
 * AMD ref: sdk/util/pipeline/AVSynchronizer.h (106 lines)
 * AMD equivalent: ssdk::util::AVSynchronizer
 * Namespace: nsdk::util
 *
 * AMD's AVSynchronizer is a dual-input pipeline sink:
 *   - VideoInput: receives decoded video frames → passes to VideoPresenter
 *   - AudioInput: receives decoded audio buffers → passes to AudioPresenter
 *   - Audio-behind-video compensation: drops late audio packets (>80ms behind)
 *   - Rolling average desync tracking (100-sample window)
 *   - Sequential drop limit (max 50 consecutive drops before accepting desync)
 *   - Stats manager integration (latency tracking, desync reporting)
 *   - First-frame PTS calibration for both audio and video
 *
 * Our version simplifies the pipeline slot architecture (no AMF PipelineSlot)
 * but implements the same sync logic, stats integration, and audio compensation.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "util/stats/ClientStatsManager.h"

#include <cstdint>
#include <deque>
#include <mutex>
#include <memory>
#include <atomic>
#include <chrono>

namespace nsdk::util
{
    class AVSynchronizer
    {
    public:
        typedef std::shared_ptr<AVSynchronizer> Ptr;

        /// Sync decision returned to the caller.
        enum class SyncAction
        {
            PRESENT,        // Present the frame now
            WAIT,           // Frame is early — wait before presenting
            DROP,           // Frame is too late — drop it
            REPEAT          // No new frame — repeat the last one
        };

        struct Config
        {
            int64_t syncToleranceUs     = 40'000;   // ±40ms lip-sync window
            int64_t maxDriftUs          = 200'000;  // 200ms max drift before hard reset
            int64_t dropThresholdUs     = 80'000;   // Drop frames >80ms late
            bool    audioIsMaster       = true;     // Audio clock is master

            // AMD-specific audio compensation parameters
            int64_t maxAudioLateByUs    = 80'000;   // AMD: MAX_AUDIO_LATE_BY = 80ms
            int     maxSeqDroppedAudio  = 50;       // AMD: MAX_SEQ_DROPPED_AUDIO_PACKETS = 50
            size_t  averagingSampleSize = 100;       // AMD: AVERAGING_SAMPLE_SIZE = 100
        };

        AVSynchronizer();
        ~AVSynchronizer();

        void Init(const Config& config);
        void Reset();

        // ── Clock management ─────────────────────────────────────────────

        /// Update the audio clock with the latest audio PTS.
        void UpdateAudioClock(int64_t audioPtsUs);

        /// Update the video clock with the latest video PTS.
        void UpdateVideoClock(int64_t videoPtsUs);

        /// Set the stream start time (first frame PTS).
        void SetStreamStartTime(int64_t startPtsUs);

        // ── Sync decisions ───────────────────────────────────────────────

        /// Determine what to do with a video frame given its PTS.
        /// Returns the action and the wait time (if WAIT).
        SyncAction EvaluateVideoFrame(int64_t videoPtsUs, int64_t* waitUs = nullptr) const;

        /// Determine what to do with an audio frame given its PTS.
        /// AMD: SubmitAudioInput with audio-behind-video compensation.
        /// Returns true if the audio should be played, false if it should be dropped.
        bool EvaluateAudioFrame(int64_t audioPtsUs);

        // ── Stats integration (AMD: SetStatsManager + UpdateStats) ───────

        void SetStatsManager(ClientStatsManager::Ptr statsManager);

        /// Update latency stats from a presented video frame.
        /// AMD: UpdateStats reads origin PTS and client PTS from frame properties.
        void UpdateVideoStats(int64_t originPtsUs, int64_t clientPtsUs);

        // ── Queries ──────────────────────────────────────────────────────

        /// Get current A/V drift in microseconds (positive = video ahead).
        int64_t GetDriftUs() const;

        /// Check if sync is within tolerance.
        bool IsInSync() const;

        /// Get the current master clock value in microseconds.
        int64_t GetMasterClockUs() const;

        /// Get the rolling average A/V desync in microseconds.
        int64_t GetAverageDesyncUs() const;

    private:
        int64_t GetWallClockUs() const;

        Config              m_Config;
        mutable std::recursive_mutex  m_Guard;

        // Video state
        int64_t             m_LastVideoPts       = -1;
        bool                m_FirstVideoFrame    = true;
        int64_t             m_FirstVideoPts      = 0;

        // Audio state
        int64_t             m_AudioPtsUs         = 0;
        bool                m_FirstAudioPacket   = true;
        int64_t             m_FirstAudioPts      = 0;

        // Stream timing
        int64_t             m_StreamStartPtsUs   = 0;
        int64_t             m_WallClockStartUs   = 0;
        bool                m_Started            = false;

        // AMD audio-behind-video compensation state
        int                 m_SequentiallyDroppedAudioSamplesCnt = 0;
        int64_t             m_DesyncToIgnore     = 0;
        bool                m_ResetAVSync        = false;
        std::deque<int64_t> m_AverageAVDesyncQueue;

        // Stats manager (AMD: UpdateClientLatency, UpdateFullLatencyAndFramerate, UpdateAudioStatistics)
        ClientStatsManager::Ptr m_StatsManager;

        using Clock = std::chrono::steady_clock;
        Clock::time_point   m_WallClockEpoch;
    };

} // namespace nsdk::util

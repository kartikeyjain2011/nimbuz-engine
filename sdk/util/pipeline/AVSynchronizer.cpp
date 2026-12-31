/*
 * NimbusStream SDK — Audio-Video Synchronizer (Implementation)
 *
 * AMD ref: sdk/util/pipeline/AVSynchronizer.cpp (264 lines)
 * AMD equivalent: ssdk::util::AVSynchronizer
 * Namespace: nsdk::util
 *
 * AMD's sync logic replicated:
 *   - Video: passes through to presenter with PTS calibration + latency stats
 *   - Audio: compensates for late packets by dropping audio that's >80ms behind video
 *   - Rolling average desync: 100-sample window of (videoPts - audioPts)
 *   - Sequential drop limit: max 50 consecutive drops, then accept the desync
 *   - Stats: UpdateClientLatency, UpdateFullLatencyAndFramerate, UpdateAudioStatistics
 *   - First-frame PTS calibration for both audio and video streams
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "AVSynchronizer.h"

#include <iostream>
#include <numeric>
#include <algorithm>
#include <cmath>

namespace nsdk::util
{
    AVSynchronizer::AVSynchronizer()
        : m_WallClockEpoch(Clock::now())
    {
    }

    AVSynchronizer::~AVSynchronizer() = default;

    void AVSynchronizer::Init(const Config& config)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Config = config;
        m_WallClockEpoch = Clock::now();
        m_Started = false;
        m_FirstVideoFrame = true;
        m_FirstAudioPacket = true;
        m_FirstVideoPts = 0;
        m_FirstAudioPts = 0;
        m_LastVideoPts = -1;
        m_AudioPtsUs = 0;
        m_SequentiallyDroppedAudioSamplesCnt = 0;
        m_DesyncToIgnore = 0;
        m_ResetAVSync = false;
        m_AverageAVDesyncQueue.clear();
    }

    void AVSynchronizer::Reset()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_AudioPtsUs = 0;
        m_LastVideoPts = -1;
        m_StreamStartPtsUs = 0;
        m_WallClockStartUs = 0;
        m_Started = false;
        m_FirstVideoFrame = true;
        m_FirstAudioPacket = true;
        m_FirstVideoPts = 0;
        m_FirstAudioPts = 0;
        m_SequentiallyDroppedAudioSamplesCnt = 0;
        m_DesyncToIgnore = 0;
        m_ResetAVSync = false;
        m_AverageAVDesyncQueue.clear();
        m_WallClockEpoch = Clock::now();
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Clock management
    // ─────────────────────────────────────────────────────────────────────────

    void AVSynchronizer::UpdateAudioClock(int64_t audioPtsUs)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_AudioPtsUs = audioPtsUs;

        if (!m_Started)
        {
            m_StreamStartPtsUs = audioPtsUs;
            m_WallClockStartUs = GetWallClockUs();
            m_WallClockEpoch = Clock::now();
            m_Started = true;
        }
    }

    void AVSynchronizer::UpdateVideoClock(int64_t videoPtsUs)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        // AMD: m_LastVideoPts = surface->GetPts() - m_FirstVideoPts
        if (m_FirstVideoFrame)
        {
            m_FirstVideoPts = videoPtsUs;
            m_FirstVideoFrame = false;
        }
        m_LastVideoPts = videoPtsUs - m_FirstVideoPts;

        if (!m_Started)
        {
            m_StreamStartPtsUs = videoPtsUs;
            m_WallClockStartUs = GetWallClockUs();
            m_WallClockEpoch = Clock::now();
            m_Started = true;
        }
    }

    void AVSynchronizer::SetStreamStartTime(int64_t startPtsUs)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_StreamStartPtsUs = startPtsUs;
        m_WallClockStartUs = GetWallClockUs();
        m_WallClockEpoch = Clock::now();
        m_Started = true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // EvaluateVideoFrame — sync decision for video
    //
    // AMD: Video is passed through to presenter directly (no drop/wait).
    // The sync is done on the audio side. Video just updates the clock.
    // We add optional drop/wait for cases where video is severely behind.
    // ─────────────────────────────────────────────────────────────────────────

    AVSynchronizer::SyncAction AVSynchronizer::EvaluateVideoFrame(
        int64_t videoPtsUs, int64_t* waitUs) const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (waitUs) *waitUs = 0;
        if (!m_Started) return SyncAction::PRESENT;

        // Calculate where the master clock says we should be
        int64_t masterClockUs = 0;
        if (m_Config.audioIsMaster)
        {
            masterClockUs = m_AudioPtsUs;
        }
        else
        {
            int64_t wallElapsed = GetWallClockUs() - m_WallClockStartUs;
            masterClockUs = m_StreamStartPtsUs + wallElapsed;
        }

        int64_t drift = videoPtsUs - masterClockUs;

        // Frame is too late — drop it
        if (drift < -m_Config.dropThresholdUs)
        {
            return SyncAction::DROP;
        }

        // Frame is early — wait
        if (drift > m_Config.syncToleranceUs)
        {
            if (waitUs) *waitUs = drift - m_Config.syncToleranceUs;
            return SyncAction::WAIT;
        }

        // Within tolerance — present
        return SyncAction::PRESENT;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // EvaluateAudioFrame — AMD's audio-behind-video compensation
    //
    // AMD pattern (SubmitAudioInput):
    //   1. Track first audio PTS for calibration
    //   2. If ResetAVSync flag set, clear drop counters
    //   3. Compute desync = lastVideoPts - (audioPts - firstAudioPts)
    //   4. Push to rolling average queue (100 samples)
    //   5. If average desync > 80ms + desyncToIgnore:
    //      a. Drop audio (up to 50 consecutive)
    //      b. After 50 drops, accept the desync (add to desyncToIgnore)
    //   6. If average desync < 80ms: reset drop counters
    //   7. Report average desync to stats manager
    // ─────────────────────────────────────────────────────────────────────────

    bool AVSynchronizer::EvaluateAudioFrame(int64_t audioPtsUs)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        // First audio packet calibration (AMD: m_FirstAudioPacket)
        if (m_FirstAudioPacket)
        {
            m_FirstAudioPts = audioPtsUs;
            m_FirstAudioPacket = false;
        }

        // AMD: reset sync state if flagged
        if (m_ResetAVSync)
        {
            m_SequentiallyDroppedAudioSamplesCnt = 0;
            m_DesyncToIgnore = 0;
            m_ResetAVSync = false;
        }

        // No video reference yet — play audio
        if (m_LastVideoPts == -1)
        {
            return true;
        }

        // AMD: desync = lastVideoPts - (audioPts - firstAudioPts)
        // Positive desync means audio is behind video
        int64_t desync = m_LastVideoPts - (audioPtsUs - m_FirstAudioPts);

        // Push to rolling average queue
        m_AverageAVDesyncQueue.push_back(desync);
        if (m_AverageAVDesyncQueue.size() > m_Config.averagingSampleSize)
        {
            m_AverageAVDesyncQueue.pop_front();
        }

        // Need enough samples for a meaningful average
        if (m_AverageAVDesyncQueue.size() < m_Config.averagingSampleSize)
        {
            return true;  // Not enough data yet, play audio
        }

        // Compute rolling average desync
        int64_t averageDesync = 0;
        for (int64_t d : m_AverageAVDesyncQueue)
        {
            averageDesync += d;
        }
        averageDesync /= static_cast<int64_t>(m_AverageAVDesyncQueue.size());

        // Report to stats manager (AMD: UpdateAudioStatistics)
        if (m_StatsManager != nullptr)
        {
            m_StatsManager->UpdateAudioStatistics(averageDesync);
        }

        // AMD: audio-behind-video compensation
        if (averageDesync > m_Config.maxAudioLateByUs + m_DesyncToIgnore)
        {
            if (++m_SequentiallyDroppedAudioSamplesCnt < m_Config.maxSeqDroppedAudio)
            {
                // Drop this audio packet to let the stream catch up
                return false;
            }
            else
            {
                // AMD: "Failed to resync audio and video, accepting desync"
                // After too many consecutive drops, accept the current desync
                // and stop dropping. This prevents infinite audio silence.
                m_DesyncToIgnore += averageDesync;
                m_SequentiallyDroppedAudioSamplesCnt = 0;
                std::cerr << "[AVSynchronizer] Accepting audio desync of "
                          << (averageDesync / 1000) << "ms\n";
            }
        }
        else if (averageDesync < m_Config.maxAudioLateByUs)
        {
            // Audio is in sync or ahead — reset drop counters
            m_SequentiallyDroppedAudioSamplesCnt = 0;
            m_DesyncToIgnore = 0;
        }

        return true;  // Play audio
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Stats integration — AMD: UpdateStats
    //
    // AMD reads origin PTS and client PTS from AMFSurface properties,
    // computes full latency (now - originPts) and client latency (now - clientPts),
    // then calls statsManager->UpdateClientLatency and UpdateFullLatencyAndFramerate.
    // ─────────────────────────────────────────────────────────────────────────

    void AVSynchronizer::SetStatsManager(ClientStatsManager::Ptr statsManager)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_StatsManager = statsManager;
    }

    void AVSynchronizer::UpdateVideoStats(int64_t originPtsUs, int64_t clientPtsUs)
    {
        ClientStatsManager::Ptr statsManager;
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            statsManager = m_StatsManager;
        }

        if (statsManager == nullptr) return;

        auto now = std::chrono::steady_clock::now().time_since_epoch();
        int64_t nowUs = std::chrono::duration_cast<std::chrono::microseconds>(now).count();

        // AMD: fullLatency = now - originPts (capture-to-display)
        if (originPtsUs > 0)
        {
            int64_t fullLatency = nowUs - originPtsUs;
            if (fullLatency > 0 && fullLatency < 10'000'000)  // Sanity: <10s
            {
                statsManager->UpdateFullLatencyAndFramerate(fullLatency);
            }
        }

        // AMD: clientLatency = now - clientPts (decode-to-display)
        if (clientPtsUs > 0)
        {
            int64_t clientLatency = nowUs - clientPtsUs;
            if (clientLatency > 0 && clientLatency < 10'000'000)
            {
                statsManager->UpdateClientLatency(clientLatency);
            }
        }

        // Trigger periodic stats send
        statsManager->SendStatistics();
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Queries
    // ─────────────────────────────────────────────────────────────────────────

    int64_t AVSynchronizer::GetDriftUs() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (m_LastVideoPts == -1) return 0;
        return m_LastVideoPts - (m_AudioPtsUs - m_FirstAudioPts);
    }

    bool AVSynchronizer::IsInSync() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (m_LastVideoPts == -1) return true;
        int64_t drift = m_LastVideoPts - (m_AudioPtsUs - m_FirstAudioPts);
        return (drift >= -m_Config.syncToleranceUs && drift <= m_Config.syncToleranceUs);
    }

    int64_t AVSynchronizer::GetMasterClockUs() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (m_Config.audioIsMaster)
        {
            return m_AudioPtsUs;
        }
        return (m_LastVideoPts >= 0) ? m_LastVideoPts + m_FirstVideoPts : 0;
    }

    int64_t AVSynchronizer::GetAverageDesyncUs() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (m_AverageAVDesyncQueue.empty()) return 0;

        int64_t sum = 0;
        for (int64_t d : m_AverageAVDesyncQueue)
        {
            sum += d;
        }
        return sum / static_cast<int64_t>(m_AverageAVDesyncQueue.size());
    }

    int64_t AVSynchronizer::GetWallClockUs() const
    {
        auto now = Clock::now();
        return std::chrono::duration_cast<std::chrono::microseconds>(
            now - m_WallClockEpoch).count();
    }

} // namespace nsdk::util

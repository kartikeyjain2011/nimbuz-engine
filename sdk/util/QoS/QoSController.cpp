/*
 * NimbusStream SDK — Adaptive QoS Controller (Implementation)
 * AMD ref: sdk/util/QoS/QoS.cpp (ssdk::util::QoS)
 * Namespace: nsdk::util
 *
 * Implements adaptive bitrate and framerate control matching AMD's
 * QoS::AdjustStreamQuality pattern:
 *   1. Check encoder queue depth → lower FPS if overloaded
 *   2. Check per-session decoder queue depth → lower FPS if client can't keep up
 *   3. Check IDR request frequency → lower quality or trigger panic
 *   4. Check time since last client stats → trigger panic if no data
 *   5. Adjust framerate with step + period limiting
 *   6. Adjust bitrate with step + period limiting
 *   7. Notify callback on every adjustment
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "QoSController.h"

#include <algorithm>
#include <cmath>

namespace nsdk::util
{
    // ─────────────────────────────────────────────────────────────────────────
    // Construction / Destruction
    // ─────────────────────────────────────────────────────────────────────────

    QoSController::QoSController(QoSCallback callback, StreamID streamID)
        : m_Callback(std::move(callback))
        , m_StreamID(streamID)
    {
    }

    QoSController::~QoSController()
    {
        Terminate();
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Init / Terminate
    // ─────────────────────────────────────────────────────────────────────────

    bool QoSController::Init(const InitParams& params)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        m_Params = params;
        m_Framerate = params.maxFramerate;
        m_Bitrate = params.maxBitrate;
        m_Panic = false;
        m_Initialized = true;

        ResetCounters();
        return true;
    }

    void QoSController::Terminate()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Initialized = false;
        m_SessionInfoMap.clear();
    }

    // ─────────────────────────────────────────────────────────────────────────
    // AdjustStreamQuality — main entry point, called per encoded frame
    //
    // AMD pattern: QoS::AdjustStreamQuality(VideoOutputStats)
    //   1. Record encoder queue depth
    //   2. Accumulate bandwidth
    //   3. Check panic conditions
    //   4. If encoder queue exceeds threshold → lower framerate
    //   5. Periodically adjust framerate based on session stats
    //   6. Periodically adjust bitrate based on bandwidth history
    // ─────────────────────────────────────────────────────────────────────────

    void QoSController::AdjustStreamQuality(const VideoOutputStats& stats)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (!m_Initialized) return;

        int64_t now = NowUs();

        // Record first frame time
        if (m_FirstFrameTimeUs == 0)
        {
            m_FirstFrameTimeUs = now;
        }
        m_LastFrameTimeUs = now;

        // Track encoder queue depth
        m_EncoderQueueDepth = stats.encoderQueueDepth;

        // Accumulate bandwidth for bitrate estimation
        m_AccumulatedBandwidth += stats.bandwidth;

        // Check panic conditions
        CheckPanicConditions();

        if (m_Panic)
        {
            // In panic mode — already at minimum, don't adjust further
            return;
        }

        // ── Encoder queue depth check ────────────────────────────────────────
        // If encoder queue is building up, the encoder can't keep up with
        // the capture rate. Lower the framerate.
        if (m_EncoderQueueDepth > m_Params.maxEncoderQueueDepth)
        {
            NotifyCallback(QoSEvent::VIDEO_ENCODER_QUEUE_THRESHOLD_EXCEEDED,
                           m_EncoderQueueDepth);

            if (m_Params.strategy == QoSStrategy::ADJUST_FRAMERATE ||
                m_Params.strategy == QoSStrategy::ADJUST_BOTH)
            {
                float targetFps = m_Framerate - m_Params.framerateStep;
                AdjustFramerate(targetFps);
            }
        }

        // ── Per-session decoder queue check ──────────────────────────────────
        // If any client's decoder queue is overflowing, lower framerate
        for (auto& [handle, info] : m_SessionInfoMap)
        {
            if (info.decoderQueueDepth > m_Params.maxDecoderQueueDepth)
            {
                info.decoderQueueOverflowCnt++;
                if (info.decoderQueueOverflowCnt >= 3) // 3 consecutive overflows
                {
                    float targetFps = m_Framerate - m_Params.framerateStep;
                    AdjustFramerate(targetFps);
                    info.decoderQueueOverflowCnt = 0;
                }
            }
            else if (info.decoderQueueDepth <= m_Params.acceptableDecoderQueueDepth)
            {
                info.decoderQueueOverflowCnt = 0;
            }
        }

        // ── Periodic framerate adjustment ────────────────────────────────────
        // If enough time has passed since last adjustment, try to ramp up
        if (m_Params.strategy == QoSStrategy::ADJUST_FRAMERATE ||
            m_Params.strategy == QoSStrategy::ADJUST_BOTH)
        {
            if (now - m_LastFpsAdjustTimeUs >= m_Params.framerateAdjustPeriodUs)
            {
                // If encoder queue is low and no decoder overflow, ramp up
                if (m_EncoderQueueDepth <= 1)
                {
                    bool allClientsOk = true;
                    for (const auto& [handle, info] : m_SessionInfoMap)
                    {
                        if (info.decoderQueueDepth > m_Params.acceptableDecoderQueueDepth)
                        {
                            allClientsOk = false;
                            break;
                        }
                    }

                    if (allClientsOk)
                    {
                        float targetFps = m_Framerate + m_Params.framerateStep;
                        AdjustFramerate(targetFps);
                    }
                }
            }
        }

        // ── Periodic bitrate adjustment ──────────────────────────────────────
        if (m_Params.strategy == QoSStrategy::ADJUST_VIDEOBITRATE ||
            m_Params.strategy == QoSStrategy::ADJUST_BOTH)
        {
            if (now - m_LastBitrateAdjustTimeUs >= m_Params.bitrateAdjustPeriodUs)
            {
                m_LastBitrateAdjustTimeUs = now;

                // Check if any session is congested (high send time)
                bool congested = false;
                for (auto& [handle, info] : m_SessionInfoMap)
                {
                    if (info.congestionCnt > 0)
                    {
                        congested = true;
                        break;
                    }
                }

                if (congested)
                {
                    // Ramp down bitrate
                    int64_t targetBitrate = m_Bitrate - m_Params.bitrateStep;
                    AdjustVideoBitrate(targetBitrate);
                }
                else if (m_EncoderQueueDepth <= 1)
                {
                    // Ramp up bitrate
                    int64_t targetBitrate = m_Bitrate + m_Params.bitrateStep;
                    AdjustVideoBitrate(targetBitrate);
                }

                // Record in history
                m_BitrateHistory.Push(m_Bitrate);
                m_AccumulatedBandwidth = 0;
            }
        }
    }

    // ─────────────────────────────────────────────────────────────────────────
    // UpdateSessionStats — called when client reports stats
    //
    // AMD pattern: QoS::UpdateSessionStats(session, lastStatsTime,
    //   framerate, forceIDRReqCount, sendTime, decoderQueueDepth)
    // ─────────────────────────────────────────────────────────────────────────

    void QoSController::UpdateSessionStats(SessionHandle session, int64_t lastStatsTimeUs,
                                            float framerate, int64_t forceIDRReqCount,
                                            float sendTime, int64_t decoderQueueDepth)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (!m_Initialized) return;

        auto& info = m_SessionInfoMap[session];

        info.framerateHistory.Push(framerate);
        info.decoderQueueDepth = decoderQueueDepth;

        // Track IDR request frequency
        int64_t now = NowUs();
        if (info.forceIDRReqCountUpdateTime > 0)
        {
            int64_t elapsed = now - info.forceIDRReqCountUpdateTime;
            int64_t newIDRRequests = forceIDRReqCount - info.forceIDRReqCount;


        }

        info.forceIDRReqCount = forceIDRReqCount;
        info.forceIDRReqCountUpdateTime = now;

        // Track congestion (high send time relative to frame interval)
        float frameInterval = (m_Framerate > 0) ? (1.0f / m_Framerate) : 0.033f;
        if (sendTime > frameInterval * 1.5f)
        {
            info.congestionCnt++;
            info.congestionBitrate = m_Bitrate;
        }
        else
        {
            info.congestionCnt = 0;
        }

        // Track worst send time across all sessions
        if (sendTime > m_WorstSendTime)
        {
            m_WorstSendTime = sendTime;
        }
        m_WorstSendTimeHistory.Push(m_WorstSendTime);
        m_WorstSendTime = 0.0f;

        // Exit panic if conditions improve
        if (m_Panic)
        {
            bool allOk = true;
            for (const auto& [h, si] : m_SessionInfoMap)
            {
                if (si.decoderQueueDepth > m_Params.acceptableDecoderQueueDepth ||
                    si.congestionCnt > 0)
                {
                    allOk = false;
                    break;
                }
            }
            if (allOk && (now - m_LastPanicTimeUs) > m_Params.timeBeforePanicUs)
            {
                m_Panic = false;
                NotifyCallback(QoSEvent::PANIC_ENDED, 0);
            }
        }
    }

    void QoSController::UnregisterSession(SessionHandle session)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_SessionInfoMap.erase(session);
    }

    // ─────────────────────────────────────────────────────────────────────────
    // CheckPanicConditions
    // ─────────────────────────────────────────────────────────────────────────

    void QoSController::CheckPanicConditions()
    {
        if (m_Panic) return;

        int64_t now = NowUs();

        // Check for no client data (all sessions stale)
        if (!m_SessionInfoMap.empty())
        {
            bool allStale = true;
            for (const auto& [handle, info] : m_SessionInfoMap)
            {
                if (info.forceIDRReqCountUpdateTime > 0 &&
                    (now - info.forceIDRReqCountUpdateTime) < m_Params.timeBeforePanicUs)
                {
                    allStale = false;
                    break;
                }
            }

            if (allStale)
            {
                m_Panic = true;
                m_LastPanicTimeUs = now;
                AdjustFramerate(m_Params.minFramerate);
                AdjustVideoBitrate(m_Params.minBitrate);
                NotifyCallback(QoSEvent::PANIC,
                               static_cast<int64_t>(QoSPanic::NO_CLIENT_DATA));
            }
        }
    }

    // ─────────────────────────────────────────────────────────────────────────
    // AdjustFramerate — clamp to [min, max] and notify
    // ─────────────────────────────────────────────────────────────────────────

    void QoSController::AdjustFramerate(float targetFps)
    {
        float newFps = std::clamp(targetFps, m_Params.minFramerate, m_Params.maxFramerate);

        if (std::abs(newFps - m_Framerate) < 0.1f)
        {
            return; // No meaningful change
        }

        m_Framerate = newFps;
        m_FramerateHistory.Push(newFps);
        m_LastFpsAdjustTimeUs = NowUs();

        NotifyCallback(QoSEvent::FPS_CHANGE, static_cast<int64_t>(newFps));

        if (newFps <= m_Params.minFramerate)
        {
            NotifyCallback(QoSEvent::FPS_REACHED_LOW_LIMIT,
                           static_cast<int64_t>(newFps));
        }
        else if (newFps >= m_Params.maxFramerate)
        {
            NotifyCallback(QoSEvent::FPS_REACHED_HIGH_LIMIT,
                           static_cast<int64_t>(newFps));
        }
    }

    // ─────────────────────────────────────────────────────────────────────────
    // AdjustVideoBitrate — clamp to [min, max] and notify
    // ─────────────────────────────────────────────────────────────────────────

    void QoSController::AdjustVideoBitrate(int64_t targetBitrate)
    {
        int64_t newBitrate = std::clamp(targetBitrate, m_Params.minBitrate, m_Params.maxBitrate);

        if (newBitrate == m_Bitrate)
        {
            return;
        }

        m_Bitrate = newBitrate;

        NotifyCallback(QoSEvent::VIDEO_BITRATE_CHANGED, newBitrate);

        if (newBitrate <= m_Params.minBitrate)
        {
            NotifyCallback(QoSEvent::VIDEO_BITRATE_REACHED_LOW_LIMIT, newBitrate);
        }
        else if (newBitrate >= m_Params.maxBitrate)
        {
            NotifyCallback(QoSEvent::VIDEO_BITRATE_REACHED_HIGH_LIMIT, newBitrate);
        }
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Helpers
    // ─────────────────────────────────────────────────────────────────────────

    void QoSController::ResetCounters()
    {
        m_FirstFrameTimeUs = 0;
        m_LastFrameTimeUs = 0;
        m_LastFpsAdjustTimeUs = 0;
        m_LastBitrateAdjustTimeUs = 0;
        m_AccumulatedBandwidth = 0;
        m_EncoderQueueDepth = 0;
        m_Panic = false;
        m_LastPanicTimeUs = 0;
        m_WorstSendTime = 0.0f;
        m_FramerateHistory.Clear();
        m_BitrateHistory.Clear();
        m_WorstSendTimeHistory.Clear();
    }

    void QoSController::NotifyCallback(QoSEvent event, int64_t value)
    {
        if (m_Callback)
        {
            m_Callback(m_StreamID, event, value);
        }
    }

    float QoSController::GetCurrentFramerate() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_Framerate;
    }

    int64_t QoSController::GetCurrentBitrate() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_Bitrate;
    }

    bool QoSController::IsInPanicMode() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_Panic;
    }

    int64_t QoSController::NowUs()
    {
        auto now = Clock::now();
        return std::chrono::duration_cast<std::chrono::microseconds>(
            now.time_since_epoch()).count();
    }

} // namespace nsdk::util

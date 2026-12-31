/*
 * NimbusStream SDK — Adaptive QoS Controller
 * AMD ref: sdk/util/QoS/QoS.h (ssdk::util::QoS)
 * Namespace: nsdk::util
 *
 * Adaptive quality controller for cloud gaming streaming.
 * Monitors encoder queue depth, client decoder stats, IDR request
 * frequency, and network conditions. Adjusts video bitrate and
 * framerate independently with configurable step sizes and periods.
 *
 * Matches AMD's QoS architecture:
 *   - QoSStrategy: ADJUST_NONE / FRAMERATE / VIDEOBITRATE / BOTH
 *   - QoSEvent callback: PANIC, FPS_CHANGE, BITRATE_CHANGED, etc.
 *   - Per-session stats tracking (framerate, IDR count, decoder queue)
 *   - ValueHistory for smoothing adjustments
 *   - Panic mode: NO_CLIENT_DATA, TOO_MANY_IDR_REQUESTS, CLIENT_CANT_KEEP_UP
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>
#include <mutex>
#include <memory>
#include <functional>
#include <chrono>
#include <map>
#include <array>

namespace nsdk::util
{
    // ─────────────────────────────────────────────────────────────────────────
    // ValueHistory — sliding window for smoothing metrics
    // AMD ref: sdk/util/QoS/ValueHistory.h
    // ─────────────────────────────────────────────────────────────────────────

    template<typename T, size_t N>
    class ValueHistory
    {
    public:
        void Push(T value)
        {
            m_Values[m_Index % N] = value;
            ++m_Index;
            if (m_Count < N) ++m_Count;
        }

        T GetAverage() const
        {
            if (m_Count == 0) return T{};
            T sum = T{};
            for (size_t i = 0; i < m_Count; ++i)
            {
                sum += m_Values[i];
            }
            return sum / static_cast<T>(m_Count);
        }

        T GetMin() const
        {
            if (m_Count == 0) return T{};
            T minVal = m_Values[0];
            for (size_t i = 1; i < m_Count; ++i)
            {
                if (m_Values[i] < minVal) minVal = m_Values[i];
            }
            return minVal;
        }

        T GetMax() const
        {
            if (m_Count == 0) return T{};
            T maxVal = m_Values[0];
            for (size_t i = 1; i < m_Count; ++i)
            {
                if (m_Values[i] > maxVal) maxVal = m_Values[i];
            }
            return maxVal;
        }

        T GetLast() const
        {
            if (m_Count == 0) return T{};
            return m_Values[(m_Index - 1) % N];
        }

        size_t GetCount() const { return m_Count; }
        void Clear() { m_Index = 0; m_Count = 0; }

    private:
        std::array<T, N>    m_Values = {};
        size_t              m_Index = 0;
        size_t              m_Count = 0;
    };

    // ─────────────────────────────────────────────────────────────────────────
    // QoSController
    // ─────────────────────────────────────────────────────────────────────────

    using SessionHandle = uint64_t;
    using StreamID = int32_t;

    class QoSController
    {
    public:
        typedef std::shared_ptr<QoSController> Ptr;

        // ── Enums (match AMD's QoS enums) ────────────────────────────────────

        enum class QoSEvent
        {
            PANIC,
            PANIC_ENDED,
            FPS_CHANGE,
            FPS_REACHED_LOW_LIMIT,
            FPS_REACHED_HIGH_LIMIT,
            VIDEO_BITRATE_CHANGED,
            VIDEO_BITRATE_REACHED_LOW_LIMIT,
            VIDEO_BITRATE_REACHED_HIGH_LIMIT,
            VIDEO_ENCODER_QUEUE_THRESHOLD_EXCEEDED
        };

        enum class QoSPanic
        {
            NO_CLIENT_DATA,
            TOO_MANY_IDR_REQUESTS,
            CLIENT_CANT_KEEP_UP
        };

        enum class QoSStrategy
        {
            ADJUST_NONE,
            ADJUST_FRAMERATE,
            ADJUST_VIDEOBITRATE,
            ADJUST_BOTH
        };

        // ── Callback ─────────────────────────────────────────────────────────

        using QoSCallback = std::function<void(StreamID streamID, QoSEvent event, int64_t value)>;

        // ── Init params (match AMD's QoS::InitParams) ────────────────────────

        struct InitParams
        {
            int64_t     timeBeforePanicUs       = 5'000'000;    // 5 seconds in microseconds
            int64_t     thresholdIDR            = 3;            // IDR requests per stat interval to lower quality
            int64_t     panicThresholdIDR       = 10;           // IDR requests to trigger panic
            int64_t     maxEncoderQueueDepth    = 1;            // max frames in encoder before lowering FPS
            int64_t     acceptableDecoderQueueDepth = 2;        // acceptable decoder queue depth
            int64_t     maxDecoderQueueDepth    = 5;            // max decoder queue before lowering FPS
            QoSStrategy strategy                = QoSStrategy::ADJUST_BOTH;

            float       minFramerate            = 15.0f;
            float       maxFramerate            = 120.0f;
            float       framerateStep           = 5.0f;
            int64_t     framerateAdjustPeriodUs = 5'000'000;    // 5 seconds

            int64_t     minBitrate              = 500'000;      // 500 Kbps
            int64_t     maxBitrate              = 50'000'000;   // 50 Mbps
            int64_t     bitrateStep             = 1'000'000;    // 1 Mbps
            int64_t     bitrateAdjustPeriodUs   = 10'000'000;   // 10 seconds
        };

        // ── Video output stats (match AMD's QoS::VideoOutputStats) ───────────

        struct VideoOutputStats
        {
            int64_t     encoderQueueDepth       = 0;
            int64_t     encoderTargetBitrate    = 0;
            float       encoderTargetFramerate  = 0.0f;
            int64_t     bandwidth               = 0;    // bytes per frame
        };

        // ── Construction ─────────────────────────────────────────────────────

        QoSController(QoSCallback callback, StreamID streamID);
        ~QoSController();

        bool Init(const InitParams& params);
        void Terminate();

        // ── Main adjustment entry point ──────────────────────────────────────

        /// Called after each encoded frame with current encoder stats.
        /// Evaluates conditions and adjusts framerate/bitrate as needed.
        void AdjustStreamQuality(const VideoOutputStats& stats);

        /// Called when client session stats are received.
        void UpdateSessionStats(SessionHandle session, int64_t lastStatsTimeUs,
                                float framerate, int64_t forceIDRReqCount,
                                float sendTime, int64_t decoderQueueDepth);

        /// Called when a session disconnects.
        void UnregisterSession(SessionHandle session);

        // ── Queries ──────────────────────────────────────────────────────────

        float GetCurrentFramerate() const;
        int64_t GetCurrentBitrate() const;
        bool IsInPanicMode() const;
        bool IsInitialized() const { return m_Initialized; }

    private:
        void ResetCounters();
        void AdjustFramerate(float targetFps);
        void AdjustVideoBitrate(int64_t targetBitrate);
        void NotifyCallback(QoSEvent event, int64_t value);
        void CheckPanicConditions();

        using Clock = std::chrono::steady_clock;
        using TimePoint = Clock::time_point;

        static int64_t NowUs();

        // ── Per-session info (match AMD's SessionInfo) ───────────────────────

        struct SessionInfo
        {
            ValueHistory<float, 1>  framerateHistory;
            int64_t                 forceIDRReqCount        = 0;
            int64_t                 forceIDRReqCountUpdateTime = 0;
            int64_t                 decoderQueueDepth       = 0;
            int                     decoderQueueOverflowCnt = 0;
            float                   decoderQueueOverflowFps = 0.0f;
            int                     congestionCnt           = 0;
            int64_t                 congestionBitrate       = 0;
        };

        QoSCallback                 m_Callback;
        StreamID                    m_StreamID;
        mutable std::recursive_mutex          m_Guard;
        bool                        m_Initialized = false;
        InitParams                  m_Params;

        int64_t                     m_FirstFrameTimeUs      = 0;
        int64_t                     m_LastFrameTimeUs       = 0;

        float                       m_Framerate             = 0.0f;
        ValueHistory<float, 10>     m_FramerateHistory;
        int64_t                     m_LastFpsAdjustTimeUs   = 0;

        int64_t                     m_AccumulatedBandwidth  = 0;

        ValueHistory<int64_t, 4>    m_BitrateHistory;
        int64_t                     m_Bitrate               = 0;
        int64_t                     m_LastBitrateAdjustTimeUs = 0;

        int64_t                     m_EncoderQueueDepth     = 0;
        bool                        m_Panic                 = false;
        int64_t                     m_LastPanicTimeUs       = 0;

        std::map<SessionHandle, SessionInfo> m_SessionInfoMap;
        float                       m_WorstSendTime         = 0.0f;
        ValueHistory<float, 5>      m_WorstSendTimeHistory;
    };

} // namespace nsdk::util

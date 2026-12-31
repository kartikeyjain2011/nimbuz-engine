   /*
 * NimbusStream SDK — Adaptive Bitrate Engine (Enterprise)
 *
 * Architecture: AMD Streaming SDK QoS 1:1 clone + Red5/Ant Media profile
 * switching + WebRTC GCC/RTCStats signals + NVIDIA resolution downscaling.
 *
 * References:
 *   AMD Streaming SDK QoS (.amd-sdk-ref/sdk/util/QoS/QoS.h):
 *     - QoSEvent callback system: PANIC, FPS_CHANGE, BITRATE_CHANGED, etc.
 *     - QoSPanic reason enum: NO_CLIENT_DATA / TOO_MANY_IDR_REQUESTS / CLIENT_CANT_KEEP_UP
 *     - QoSCallback::OnQoSEvent(streamID, event, value)
 *     - NotifyCallback() dispatches typed events to callback interface
 *     - ValueHistory windowed averages (not EWMA)
 *     - timeBeforePanic: don't react until real client data arrives
 *     - Step-based adjustments with separate periods for FPS vs bitrate
 *     - Panic mode: drop to min and wait
 *     - ResetCounters() on last session disconnect
 *     - IDR threshold tracking: thresholdIDR / panicThresholdIDR / m_ForceIDRReqCount
 *     - Timestamp guard: m_ForceIDRReqCountUpdateTime < lastStatsTime
 *
 *   Red5 Pro WebRTC ABR:
 *     - Provisioned ABR ladder (pre-defined profiles)
 *     - Server monitors bandwidth and selects optimal profile
 *     - Dynamic upgrading/downgrading based on network conditions
 *     - Resolution downscaling via NvEncReconfigureEncoder
 *
 *   Ant Media Server ABR:
 *     - Stats-based switching (statsBasedABREnabled toggle)
 *     - Server monitors real-time bandwidth per viewer
 *     - Automatic profile switching between 3-5 defined profiles
 *
 *   NVIDIA NVENC §8.4:
 *     - NvEncReconfigureEncoder for on-the-fly bitrate/fps/resolution changes
 *     - forceIDR=1 + resetEncoder=1 on resolution change
 *     - VBV buffer = bitrate/fps for cloud gaming
 *
 * Key differences from the basic version:
 *   1. QoSEvent enum + QoSCallback interface (AMD 1:1)
 *   2. QoSPanic reason enum (AMD 1:1)
 *   3. NotifyCallback() dispatches typed events (AMD 1:1)
 *   4. IDR threshold tracking with timestamp guard (AMD 1:1)
 *   5. Provisioned profiles with SetProfiles/GetCurrentProfile/SelectOptimalProfile
 *   6. statsBasedABREnabled toggle (Ant Media pattern)
 *   7. WebRTC RTCStatsReport signals: RTT, jitter, packet loss
 *   8. Resolution downscaling when bitrate drops below threshold (Red5 pattern)
 *   9. ValueAverage helper for per-interval stats
 *  10. All AMD limit-reached events (FPS/bitrate low/high limits)
 *
 * Namespace: nsdk::video
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>
#include <atomic>
#include <memory>
#include <mutex>
#include <chrono>
#include <functional>
#include <map>
#include <vector>
#include <string>

#include "../util/QoS/ValueHistory.h"
#include "BandwidthRecovery.h"
#include "EnterpriseRateControl.h"

namespace nsdk::video
{
    class ABREngine
    {
    public:
        typedef std::shared_ptr<ABREngine> Ptr;

        // ── QoS Event (AMD 1:1) ─────────────────────────────────────────
        // Matches ssdk::util::QoS::QoSEvent exactly.
        enum class QoSEvent
        {
            PANIC,                                  // Panic mode triggered, value = QoSPanic reason
            PANIC_ENDED,                            // Panic mode ended
            FPS_CHANGE,                             // FPS about to change, value = new float fps
            FPS_REACHED_LOW_LIMIT,                  // FPS hit minimum, value = float fps
            FPS_REACHED_HIGH_LIMIT,                 // FPS hit maximum, value = float fps
            VIDEO_BITRATE_CHANGED,                  // Bitrate about to change, value = int64_t bps
            VIDEO_BITRATE_REACHED_LOW_LIMIT,        // Bitrate hit minimum, value = int64_t bps
            VIDEO_BITRATE_REACHED_HIGH_LIMIT,       // Bitrate hit maximum, value = int64_t bps
            VIDEO_ENCODER_QUEUE_THRESHOLD_EXCEEDED, // Encoder queue overloaded, value = int64_t depth

            // Enterprise extensions (not in AMD)
            PROFILE_CHANGED,                        // ABR profile switched, value = int64_t profile index
            RESOLUTION_CHANGED,                     // Resolution downscaled/upscaled, value = int64_t (w<<16|h)
        };

        // ── QoS Panic Reason (AMD 1:1) ──────────────────────────────────
        // Matches ssdk::util::QoS::QoSPanic exactly.
        enum class QoSPanic
        {
            NO_CLIENT_DATA,         // No stats from client for > timeBeforePanic
            TOO_MANY_IDR_REQUESTS,  // Force IDR count exceeded panicThresholdIDR
            CLIENT_CANT_KEEP_UP     // Decoder queue depth exceeded maxDecoderQueueDepth
        };

        // ── Strategy (AMD 1:1) ───────────────────────────────────────────
        enum class Strategy
        {
            ADJUST_NONE,            // ABR off — stream at configured settings
            ADJUST_FRAMERATE,       // Only adjust FPS
            ADJUST_VIDEOBITRATE,    // Only adjust bitrate
            ADJUST_BOTH             // Adjust FPS and bitrate (default)
        };

        // ── QoS Callback Interface (AMD 1:1) ────────────────────────────
        // AMD uses QoSCallback::OnQoSEvent(streamID, event, AMFVariant*).
        // We use typed methods for type safety (no AMFVariant dependency).
        class Callback
        {
        public:
            virtual ~Callback() = default;

            /// Called for every QoS state change. The value interpretation
            /// depends on the event type (see QoSEvent comments above).
            virtual void OnABREvent(QoSEvent event, int64_t intValue, float floatValue) = 0;
        };

        // ── Provisioned ABR Profile (Red5/Ant Media concept) ─────────────
        // Pre-defined quality profiles. The engine selects the optimal
        // profile based on GCC bandwidth and RTCStats, then applies it
        // using AMD's step-based adjustment logic.
        struct Profile
        {
            uint32_t    bitrateBps      = 0;
            uint32_t    width           = 0;
            uint32_t    height          = 0;
            uint32_t    fps             = 0;
            const char* label           = "";

            // Minimum bandwidth required to sustain this profile.
            // SelectOptimalProfile() picks the highest profile whose
            // minBandwidthBps <= available bandwidth.
            uint32_t    minBandwidthBps = 0;
        };

        // ── WebRTC RTCStatsReport signals ────────────────────────────────
        // From RTCRemoteInboundRtpStreamStats + RTCOutboundRtpStreamStats.
        // Fed by the WebRTC transport layer.
        struct WebRTCStats
        {
            float       rttMs           = 0.0f;    // Round-trip time (ms)
            float       jitterMs        = 0.0f;    // Inter-arrival jitter (ms)
            float       packetLossRate  = 0.0f;    // 0.0–1.0 fraction
            uint32_t    nackCount       = 0;        // Total NACKs received
            uint32_t    freezeCount     = 0;        // cumulative client freezes
            bool        hasFreeze       = false;
        };

        // ── Init params (AMD 1:1 + enterprise extensions) ────────────────
        struct InitParams
        {
            // AMD QoS params (1:1)
            int64_t timeBeforePanicUs           = 5000000;  // 5s — don't react without client data
            int64_t maxEncoderQueueDepth        = 1;
            int64_t acceptableDecoderQueueDepth = 2;
            int64_t maxDecoderQueueDepth        = 5;
            // ENTERPRISE STABLE-60 POLICY: ABR adapts BITRATE (and resolution)
            // ONLY. Framerate is hard-locked at 60 and is never an adaptation
            // target, so the stream can never drop below 60 fps. (Was ADJUST_BOTH,
            // which allowed the FPS to be lowered under congestion.)
            Strategy strategy                   = Strategy::ADJUST_VIDEOBITRATE;

            // AMD IDR threshold tracking (1:1)
            int64_t thresholdIDR                = 3;        // IDR requests to lower quality
            int64_t panicThresholdIDR           = 10;       // IDR requests to trigger panic

            // Framerate adjustment (AMD pattern) — LOCKED at 60.
            // minFramerate == maxFramerate == 60 guarantees AdjustFramerate can
            // never select a value below 60 even if strategy is changed to
            // ADJUST_FRAMERATE/ADJUST_BOTH at runtime. framerateStep = 0 disables
            // any step. This is the "60 fps floor, can't go below" requirement.
            float   minFramerate                = 60.0f;
            float   maxFramerate                = 60.0f;
            float   framerateStep               = 0.0f;
            int64_t framerateAdjustPeriodUs     = 3000000;  // 3s between FPS changes

            // Bitrate adjustment (AMD pattern)
            int64_t minBitrateBps               = 1500000;  // 1.5 Mbps floor (720p30 minimum viable)
            int64_t maxBitrateBps               = 8000000;  // 8 Mbps ceiling (realistic for 3-10 Mbps links)
            int64_t bitrateStepBps              = 500000;   // 500 Kbps steps (finer granularity for low-BW)
            int64_t bitrateAdjustPeriodUs       = 3000000;  // 3s between bitrate changes (faster reaction)

            // WebRTC addition: GCC bandwidth signal
            bool    useGCCBandwidth             = true;     // Use GCC as congestion signal
            int64_t gccWarmupUs                 = 5000000;  // 5s — ignore GCC during ICE probing

            // Ant Media: stats-based ABR toggle
            bool    statsBasedABREnabled        = true;     // Master switch for ABR evaluation

            // Red5/Enterprise: resolution downscaling
            bool    enableResolutionScaling     = true;     // Allow resolution changes
            // Bitrate threshold below which resolution is downscaled.
            // When current bitrate drops below this, the engine selects a
            // lower-resolution profile (if profiles are configured) or
            // halves the resolution (if no profiles).
            int64_t resolutionDownscaleThresholdBps = 3000000; // 3 Mbps — below this, drop to 720p

            // WebRTC RTCStats thresholds
            float   maxAcceptableRttMs          = 150.0f;   // RTT above this triggers bitrate reduction
            float   maxAcceptableJitterMs       = 30.0f;    // Jitter above this triggers bitrate reduction
            float   maxAcceptablePacketLoss     = 0.05f;    // 5% loss triggers bitrate reduction

            // Enterprise: upgrade cooldown (Red5 minimumDowngradePlaybackSpan)
            int64_t upgradeCooldownUs           = 10000000; // 10s minimum at lower quality before upgrade

            // Enterprise: per-frame QP feedback thresholds
            float   qpHighThreshold             = 35.0f;    // QP above this means encoder struggling
            float   qpLowThreshold              = 25.0f;    // QP below this means headroom to increase

            // Enterprise: NACK rate threshold
            float   maxAcceptableNackRate       = 10.0f;    // NACKs/sec above this triggers bitrate reduction

            // Enterprise: encode time overload detection
            float   encodeTimeThresholdRatio    = 0.8f;     // if encodeTime > frameInterval * this, lower fps
        };

        // ── Encoder stats (AMD VideoOutputStats 1:1) ─────────────────────
        struct VideoOutputStats
        {
            int64_t encoderQueueDepth       = 0;
            int64_t encoderTargetBitrate    = 0;
            float   encoderTargetFramerate  = 0;
            int64_t bandwidth               = 0;        // Bytes sent since last call
            float   frameAvgQP              = 0;        // from NV_ENC_LOCK_BITSTREAM::frameAvgQP
            float   encodeTimeMs            = 0;        // time spent in NvEncEncodePicture + NvEncLockBitstream
        };

        // ── Reconfigure request (NVIDIA §8.4) ────────────────────────────
        struct ReconfigureRequest
        {
            uint32_t    bitrateBps;
            uint32_t    maxBitrateBps;
            uint32_t    vbvBufferSize;
            uint32_t    width;
            uint32_t    height;
            uint32_t    fps;
            bool        forceIDR;
            bool        resetEncoder;
        };

        using ReconfigureCallback = std::function<void(const ReconfigureRequest&)>;

        // ── Telemetry snapshot (enterprise dashboard/logging) ────────────
        struct TelemetrySnapshot
        {
            float       framerate           = 0;
            int64_t     bitrateBps          = 0;
            uint32_t    width               = 0;
            uint32_t    height              = 0;
            bool        panic               = false;
            int         profileIdx          = -1;
            int64_t     gccBandwidthBps     = 0;
            float       avgRtt              = 0;
            float       avgJitter           = 0;
            float       avgPacketLoss       = 0;
            float       avgQP               = 0;
            float       nackRate            = 0;
            int         sessionCount        = 0;
            Strategy    strategy            = Strategy::ADJUST_NONE;
            bool        statsEnabled        = false;
            int64_t     lastDowngradeTimeAgoUs = 0;
            float       avgEncodeTimeMs     = 0;
            int         resolutionStepIdx   = 0;
        };

        // ── Per-session strategy override (admin forced values) ──────────
        struct SessionOverride
        {
            bool    active              = false;
            int64_t forcedBitrateBps    = 0;
            float   forcedFps           = 0;
            int     forcedProfileIdx    = -1;
        };

        ABREngine();
        ~ABREngine() = default;

        // ── Lifecycle ────────────────────────────────────────────────────
        bool Init(const InitParams& params);
        void Terminate();

        // ── Configuration ────────────────────────────────────────────────
        void SetReconfigureCallback(ReconfigureCallback cb);
        void SetCallback(Callback* cb);
        void SetMaxResolution(uint32_t maxWidth, uint32_t maxHeight);

        /// Set provisioned ABR profiles (Red5/Ant Media pattern).
        /// Profiles must be sorted ascending by bitrate.
        /// The engine selects the optimal profile based on available bandwidth.
        void SetProfiles(const std::vector<Profile>& profiles);

        /// Enable/disable stats-based ABR (Ant Media statsBasedABREnabled).
        /// When disabled, the engine stops making adjustments but still
        /// collects stats and fires events.
        void SetStatsBasedABREnabled(bool enabled);

        // ── Input signals ────────────────────────────────────────────────

        /// Called every frame from MonoscopicVideoOutput with encoder stats.
        /// AMD 1:1: QoS::AdjustStreamQuality(VideoOutputStats)
        void AdjustStreamQuality(const VideoOutputStats& stats);

        /// Called when client reports stats via transport.
        /// AMD 1:1: QoS::UpdateSessionStats() — with timestamp guard.
        void UpdateSessionStats(int64_t sessionHandle, int64_t lastStatsTimeUs,
                                float clientFramerate, int64_t forceIDRReqCount,
                                float sendTimeMs, int64_t decoderQueueDepth);

        /// Called when a session disconnects.
        /// AMD 1:1: QoS::UnregisterSession() — resets counters on last disconnect.
        void UnregisterSession(int64_t sessionHandle);

        /// Legacy GCC bandwidth input. The GStreamer WebRTC transport uses
        /// ApplyWebRTCEstimatedBitrate() instead of this controller path.
        void OnGCCBitrateEstimate(uint32_t bitrateBps);

        /// Turns a rtpgccbwe estimate into the encoder target. The estimate is
        /// followed when the path is measured and loss is real. A crater while
        /// the sender is application-limited, or while loss stays at the link's
        /// background, does not move the encoder onto that crater
        /// (EnterpriseRateControl.h).
        void ApplyWebRTCEstimatedBitrate(int64_t bitrateBps);

        /// Frame rate the viewer asked for. 0 leaves client-fps checks off.
        /// A decoded rate under three quarters of this, with packet loss, cuts
        /// bitrate. It does not change the encoder frame rate.
        void SetStreamFramerate(float fps);

        /// Starts a session: drops the previous session's estimate and puts the
        /// encoder on this session's rtpgccbwe starting estimate, which GStreamer
        /// says the encoder should also use as its target. rtpgccbwe only notifies
        /// once feedback arrives and its pacer holds at most 30 ms, so until then
        /// a faster encoder reaches the network as one burst.
        void StartWebRTCEstimate(int64_t startBitrateBps);

        /// A few times a second: the rate to restart the estimator at after a false
        /// alarm, or 0 (BandwidthRecovery.h). The encoder has it already.
        int64_t PollEstimateRestart();

        /// Bounds the encoder target below the configured maximum for this session
        /// (the player's own limit); 0 removes the bound. A target above it is
        /// lowered at once. StartWebRTCEstimate clears it for the next session.
        void SetSessionBitrateLimit(int64_t limitBps);

        /// The most this picture is worth (PictureBitrate.h); 0 = not known. Holds
        /// only while the player has set no limit of their own.
        void SetPictureCeiling(int64_t ceilingBps);

        /// Legacy achieved-send-rate hook. It is not used by the GStreamer
        /// WebRTC path.
        ///
        void OnEncodedFrameProduced(size_t frameBytes);

        /// WebRTC addition: RTCStatsReport signals.
        /// Called periodically with stats from RTCRemoteInboundRtpStreamStats.
        void OnWebRTCStats(int64_t sessionHandle, const WebRTCStats& stats);

        // ── Query ────────────────────────────────────────────────────────
        float GetCurrentFramerate() const;
        int64_t GetCurrentBitrate() const;
        uint32_t GetCurrentWidth() const;
        uint32_t GetCurrentHeight() const;
        bool IsPanic() const;
        bool IsStatsBasedABREnabled() const noexcept;

        /// Get the currently active profile index (-1 if no profiles or manual mode).
        int GetCurrentProfileIndex() const;

        /// Get a copy of the currently active profile (thread-safe).
        /// Returns false if no profiles configured or no profile selected.
        bool GetCurrentProfile(Profile& outProfile) const;

        /// Get a structured snapshot of all ABR state for dashboards/logging.
        TelemetrySnapshot GetTelemetrySnapshot() const;

        /// Override ABR strategy for a specific session (admin forced values).
        void SetSessionOverride(int64_t sessionHandle, const SessionOverride& override_);

        /// Clear per-session strategy override.
        void ClearSessionOverride(int64_t sessionHandle);

    private:
        void ResetCounters();
        void AdjustFramerate(float targetFps);
        void AdjustBitrate(int64_t targetBitrate);
        void ApplyReconfigure(bool resolutionChanged);
        void UpdateWebRTCTarget(int64_t bitrateBps, int64_t now, bool lossReport);
        int64_t CeilingBps() const;

        /// Legacy loss-based policy retained for non-GStreamer callers. It is
        /// not part of the rtpgccbwe WebRTC path. Updated at most once per
        /// second from RTCStats fraction-lost:
        ///   loss > 10%  -> As_hat *= (1 - 0.5 * loss)   (multiplicative decrease)
        ///   loss <  2%  -> As_hat *= 1.05               (multiplicative increase)
        ///   2%..10%     -> hold
        /// The legacy engine then combines it with its delay estimate. Result
        /// is stored in m_LossBasedBitrate (0 = not yet established).
        void UpdateLossBasedEstimate(float fractionLost);

        /// AMD 1:1: NotifyCallback() — dispatches typed events to callback.
        void NotifyCallback(QoSEvent event, int64_t intValue = 0, float floatValue = 0.0f);

        /// Red5/Ant Media: select optimal profile based on available bandwidth.
        /// Returns profile index, or -1 if no suitable profile found.
        int SelectOptimalProfile(int64_t availableBandwidthBps) const;

        /// Red5: apply resolution downscaling when bitrate drops below threshold.
        /// Returns true if resolution was changed.
        bool EvaluateResolutionScaling();

        static int64_t NowUs();

    private:
        mutable std::recursive_mutex    m_Guard;
        ReconfigureCallback             m_ReconfigureCb;
        Callback*                       m_Callback          = nullptr;
        bool                            m_Initialized       = false;
        InitParams                      m_Params;

        // Ant Media: stats-based ABR toggle (runtime switchable)
        std::atomic<bool>               m_StatsBasedABREnabled{true};

        // Max resolution constraint (vGPU VRAM / NvFBC capture size)
        uint32_t                        m_MaxWidth          = 1920;
        uint32_t                        m_MaxHeight         = 1080;

        // Current encoder state
        float                           m_Framerate         = 0;
        int64_t                         m_Bitrate           = 0;
        int64_t                         m_SessionLimitBps   = 0;      // 0 = no player limit
        uint32_t                        m_CurrentWidth      = 0;
        uint32_t                        m_CurrentHeight     = 0;
        int64_t                         m_EncoderQueueDepth = 0;

        // Timing (AMD pattern: separate periods for FPS vs bitrate)
        int64_t                         m_FirstFrameTime    = 0;
        int64_t                         m_LastFrameTime     = 0;
        int64_t                         m_LastFpsAdjustTime = 0;
        int64_t                         m_LastBitrateAdjustTime = 0;

        // Framerate history (AMD: ValueHistory<float, 10>)
        util::ValueHistory<float, 10>   m_FramerateHistory;

        // Bitrate history (AMD: ValueHistory<int64_t, 4>)
        util::ValueHistory<int64_t, 4>  m_BitrateHistory;
        int64_t                         m_AccumulatedBandwidth = 0;

        // Send time tracking (AMD: worst send time for congestion detection)
        float                           m_WorstSendTime     = 0.0f;
        util::ValueHistory<float, 5>    m_WorstSendTimeHistory;

        // Panic state (AMD 1:1)
        bool                            m_Panic             = false;
        int64_t                         m_LastPanicTime     = 0;

        // Per-session stats (AMD 1:1 + IDR tracking + WebRTC stats)
        struct SessionInfo
        {
            // AMD 1:1 fields
            util::ValueHistory<float, 1>    framerateHistory;
            int64_t                         decoderQueueDepth           = 0;
            int                             decoderQueueOverflowCnt     = 0;
            float                           decoderQueueOverflowFps     = 0;
            int                             congestionCnt               = 0;
            int64_t                         congestionBitrate           = 0;

            // AMD IDR tracking (1:1)
            int64_t                         forceIDRReqCount            = 0;
            int64_t                         forceIDRReqCountUpdateTime  = 0;

            // WebRTC RTCStats (enterprise extension)
            util::ValueAverage<float>       rttAvg;
            util::ValueAverage<float>       jitterAvg;
            util::ValueAverage<float>       packetLossAvg;
            float                           latestLoss                  = 0.0f;
            int64_t                         lossAtUs                    = 0;

            // Enterprise: NACK rate tracking
            uint32_t                        lastNackCount               = 0;
            int64_t                         lastNackTime                = 0;
            util::ValueAverage<float>       nackRateAvg;

            uint32_t                        lastFreezeCount             = 0;
            bool                            seenFreeze                  = false;
            uint32_t                        pendingFreezes              = 0;
            float                           lastPositiveFps             = 0.0f;

            // Enterprise: per-session strategy override
            SessionOverride                 override_;
        };
        std::map<int64_t, SessionInfo>  m_Sessions;

        // GCC telemetry and legacy controller state. The GStreamer WebRTC path
        // records the estimate but does not use these values to retarget.
        util::ValueHistory<int64_t, 8>  m_GCCBitrateHistory;
        // Most recent rtpgccbwe estimate. The eight-sample average remains
        // useful for conservative downshifts, but using it for recovery keeps
        // an encoder below a currently healthy path long after GCC has raised
        // its estimate.
        int64_t                         m_LatestGCCBitrate = 0;
        int64_t                         m_GCCFirstTime      = 0;
        // AMD QoS pattern: track consecutive low GCC estimates before reacting.
        // AMD never does immediate single-estimate clamping — uses adjustment
        // periods and step-based changes. This counter filters GCC noise.
        int                             m_ConsecutiveLowGCCCount = 0;

        // Legacy loss-based estimate (not used by the GStreamer WebRTC path).
        // 0 = not yet established (no loss samples seen).
        int64_t                         m_LossBasedBitrate  = 0;
        int64_t                         m_LastLossUpdateUs  = 0;

        // Legacy achieved-rate meter. It is not fed by the GStreamer WebRTC
        // path, which takes rtpgccbwe's combined estimate directly.
        //
        // Atomic, and deliberately NOT guarded by m_Guard: the meter is fed once
        // per encoded frame from the capture/encode thread, and that thread must
        // never block on the ABR mutex. m_Guard is held across the reconfigure
        // callback (NvEncReconfigureEncoder), so taking it per frame would stall
        // a frame push behind an encoder reconfigure.
        std::atomic<int64_t>            m_AchievedBitrate{0};
        std::atomic<int64_t>            m_LastFrameUs{0};
        std::atomic<int64_t>            m_LastPauseUs{0};   // capture last stood still
        BandwidthRecovery               m_Recovery;         // under m_Guard
        EnterpriseRateControl           m_RateControl;      // under m_Guard
        int64_t                         m_LastReceiverCutUs = 0;
        int64_t                         m_PictureCeilingBps = 0;    // 0 = not known
        float                           m_StreamFps         = 0.0f;
        std::atomic<int64_t>            m_RHatWindowStartUs{0};
        std::atomic<int64_t>            m_RHatWindowBytes{0};
        // Legacy diagnostic counter for the achieved-rate cap.
        int                             m_AppLimitedCapCount = 0;
        uint32_t                        m_AppLimitedHoldCount = 0;  // GCC decreases held while app-limited
        uint32_t                        m_AppLimitedUpCapCount = 0; // GCC increases capped at 1.5 * R_hat

        // Provisioned ABR profiles (Red5/Ant Media)
        std::vector<Profile>            m_Profiles;
        int                             m_CurrentProfileIdx = -1;

        // Enterprise: upgrade cooldown timer
        int64_t                         m_LastDowngradeTime = 0;

        // Enterprise: finer resolution steps (no-profile mode)
        int                             m_ResolutionStepIdx = 0;

        // Enterprise: per-frame QP feedback
        util::ValueHistory<float, 30>   m_QPHistory;

        // Enterprise: encode time tracking
        util::ValueHistory<float, 10>   m_EncodeTimeHistory;
    };

} // namespace nsdk::video

/*
 * NimbusStream SDK — Quality of Service Manager
 * AMD ref: sdk/util/QoS/QoS.h (ssdk::util::QoS)
 * Namespace: nsdk::util
 *
 * Lowers the frame rate when a client's decoder queue or the encoder queue
 * grows (ADJUST_FRAMERATE / ADJUST_BOTH), and restores the configured maximum
 * frame rate, and bitrate if it controls it, when the last session leaves.
 *
 * Not a full port: AMD also lowers the bitrate and panics on IDR request
 * count, client frame rate, send time and missing client stats. Those inputs
 * are stored here but not acted on, so QoS never lowers the bitrate.
 *
 * On WebRTC it does not control the encoder bitrate. rtpgccbwe does, through
 * ABREngine::ApplyWebRTCEstimatedBitrate, and that transport reports every
 * client stat as 0 (WebRTCServerSessionImpl::CollectStats), so AMD's rules
 * would have nothing to work with.
 *
 * AMF types replaced:
 *   - amf::AMFVariantStruct → int64_t / float (typed callbacks)
 *   - amf::AMFCriticalSection → std::recursive_mutex
 *   - amf_pts → nsdk::npts
 *   - AMF_RESULT → bool
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "transports/transport-common/ServerTransport.h"

#include <map>
#include <memory>
#include <mutex>
#include <cstdint>

namespace nsdk::util
{
    class QoS
    {
    public:
        typedef std::shared_ptr<QoS> Ptr;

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

        class QoSCallback
        {
        public:
            virtual ~QoSCallback() = default;
            virtual void OnQoSFpsChange(transport_common::StreamID streamID, float newFps) = 0;
            virtual void OnQoSBitrateChange(transport_common::StreamID streamID, int64_t newBitrate) = 0;
            virtual void OnQoSPanic(transport_common::StreamID streamID, QoSPanic reason) = 0;
            virtual void OnQoSPanicEnded(transport_common::StreamID streamID) = 0;

            // AMD informational events (logging only, no action required)
            virtual void OnQoSFpsReachedLowLimit(transport_common::StreamID streamID, float fps) { (void)streamID; (void)fps; }
            virtual void OnQoSFpsReachedHighLimit(transport_common::StreamID streamID, float fps) { (void)streamID; (void)fps; }
            virtual void OnQoSBitrateReachedLowLimit(transport_common::StreamID streamID, int64_t bitrate) { (void)streamID; (void)bitrate; }
            virtual void OnQoSBitrateReachedHighLimit(transport_common::StreamID streamID, int64_t bitrate) { (void)streamID; (void)bitrate; }
            virtual void OnQoSEncoderQueueThresholdExceeded(transport_common::StreamID streamID, int64_t depth) { (void)streamID; (void)depth; }
        };

        struct InitParams
        {
            // npts is 100 ns (HighPrecisionClock in QoS.cpp); periods are AMD's.
            npts    timeBeforePanic             = 50000000;  // 5 s
            int64_t thresholdIDR                = 3;
            int64_t panicThresholdIDR           = 10;
            int64_t maxEncoderQueueDepth        = 1;
            int64_t acceptableDecoderQueueDepth = 2;
            int64_t maxDecoderQueueDepth        = 5;
            QoSStrategy strategy                = QoSStrategy::ADJUST_BOTH;

            float   minFramerate                = 15.0f;
            float   maxFramerate                = 60.0f;
            float   framerateStep               = 5.0f;
            npts    framerateAdjustmentPeriod    = 50000000;  // 5 s

            int64_t minBitrate                  = 1000000;   // 1 Mbps
            int64_t maxBitrate                  = 50000000;  // 50 Mbps
            int64_t bitrateStep                 = 1000000;   // 1 Mbps
            npts    bitrateAdjustmentPeriod      = 100000000; // 10 s

            // False on WebRTC, where rtpgccbwe drives the encoder: restoring the
            // ceiling when a viewer leaves would override the next session's start.
            bool    controlsBitrate             = true;
        };

        struct VideoOutputStats
        {
            int64_t encoderQueueDepth       = 0;
            int64_t encoderTargetBitrate    = 0;
            float   encoderTargetFramerate  = 0;
            int64_t bandwidth               = 0;
        };

    public:
        QoS(QoSCallback* pCallback, transport_common::StreamID streamID);
        ~QoS();

        bool Init(const InitParams& params);
        void Terminate();

        bool AdjustStreamQuality(const VideoOutputStats& stats);
        void UpdateSessionStats(transport_common::SessionHandle session, npts lastStatsTime,
                                float framerate, int64_t forceIDRReqCount, float sendTime,
                                int64_t decoderQueueDepth);
        void UnregisterSession(transport_common::SessionHandle session);

        /// The player picked a new session frame rate: it becomes the ceiling
        /// QoS restores to, and QoS may only lower the rate below it.
        void SetMaxFramerate(float fps);

    private:
        void AdjustFramerate(float targetFps);
        void AdjustBitrate(int64_t targetBitrate);

        QoSCallback*                        m_Callback      = nullptr;
        transport_common::StreamID          m_StreamID      = 0;
        mutable std::recursive_mutex                  m_Guard;
        bool                                m_Initialized   = false;
        InitParams                          m_Params;
        float                               m_ConfiguredMinFps = 15.0f;

        float                               m_CurrentFps    = 60.0f;
        int64_t                             m_CurrentBitrate = 0;
        npts                                m_LastFpsAdjust = 0;
        npts                                m_LastBitrateAdjust = 0;
        bool                                m_Panic         = false;
        npts                                m_LastPanicTime = 0;

        struct SessionInfo
        {
            float   framerate           = 0;
            int64_t forceIDRReqCount    = 0;
            npts    lastStatsTime       = 0;
            int64_t decoderQueueDepth   = 0;
            float   sendTime            = 0;
        };

        std::map<transport_common::SessionHandle, SessionInfo> m_Sessions;
    };

} // namespace nsdk::util

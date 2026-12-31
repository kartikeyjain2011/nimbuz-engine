   /*
 * NimbusStream SDK — QoS Implementation
 * Reduced port of AMD .amd-sdk-ref/sdk/util/QoS/QoS.cpp; see QoS.h for what is
 * left out and which controller drives the encoder.
 * AMF types replaced: AMFLock→lock_guard, amf_pts→npts, AMF_RESULT→bool,
 *   AMFVariant→direct typed callbacks, AMFTraceWarning→NLog
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "QoS.h"
#include "transports/transport-nimbus/NLog.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace
{
    static constexpr const char* LOG_TAG = "nsdk::util::QoS";

    inline nsdk::npts HighPrecisionClock()
    {
        auto ns = std::chrono::high_resolution_clock::now().time_since_epoch();
        return static_cast<nsdk::npts>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(ns).count() / 100);
    }

    static constexpr nsdk::npts NSDK_SECOND = 10000000LL;
}

namespace nsdk::util
{
    QoS::QoS(QoSCallback* pCallback, transport_common::StreamID streamID)
        : m_Callback(pCallback), m_StreamID(streamID) {}

    QoS::~QoS() {}

    bool QoS::Init(const InitParams& params)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (!m_Initialized)
        {
            m_Params = params;
            m_ConfiguredMinFps = params.minFramerate;
            m_CurrentFps = params.maxFramerate;
            m_CurrentBitrate = params.maxBitrate;
            m_Initialized = true;
        }
        return true;
    }

    void QoS::Terminate()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (m_Initialized)
        {
            m_Sessions.clear();
            m_Initialized = false;
        }
    }

    bool QoS::AdjustStreamQuality(const VideoOutputStats& stats)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (!m_Initialized) return false;
        if (m_Sessions.empty()) return true;

        npts now = HighPrecisionClock();

        bool lowerBitrate = false;
        bool lowerFps = false;
        float targetFps = stats.encoderTargetFramerate;
        int64_t targetBitrate = stats.encoderTargetBitrate;

        for (auto& [handle, info] : m_Sessions)
        {
            if (info.decoderQueueDepth > m_Params.maxDecoderQueueDepth)
            {
                lowerFps = true;
                NLog::Warning(LOG_TAG, "Decoder queue overflow session %lld depth %lld", (long long)handle, info.decoderQueueDepth);
            }
            else if (info.decoderQueueDepth > m_Params.acceptableDecoderQueueDepth)
            {
                lowerFps = true;
            }
        }

        // Encoder queue overloaded
        if (stats.encoderQueueDepth > m_Params.maxEncoderQueueDepth)
        {
            lowerFps = true;
        }

        // Adjust FPS
        if ((m_Params.strategy == QoSStrategy::ADJUST_FRAMERATE || m_Params.strategy == QoSStrategy::ADJUST_BOTH) &&
            (now - m_LastFpsAdjust > m_Params.framerateAdjustmentPeriod))
        {
            if (lowerFps)
                AdjustFramerate(m_CurrentFps - m_Params.framerateStep);
            else if (m_CurrentFps < targetFps)
                AdjustFramerate(m_CurrentFps + m_Params.framerateStep);
        }

        // Adjust bitrate
        if ((m_Params.strategy == QoSStrategy::ADJUST_VIDEOBITRATE || m_Params.strategy == QoSStrategy::ADJUST_BOTH) &&
            (now - m_LastBitrateAdjust > m_Params.bitrateAdjustmentPeriod))
        {
            if (lowerBitrate)
                AdjustBitrate(m_CurrentBitrate - m_Params.bitrateStep);
            else if (m_CurrentBitrate < targetBitrate)
                AdjustBitrate(m_CurrentBitrate + m_Params.bitrateStep);
        }

        return true;
    }

    void QoS::UpdateSessionStats(transport_common::SessionHandle session, npts lastStatsTime,
                                  float framerate, int64_t forceIDRReqCount, float sendTime,
                                  int64_t decoderQueueDepth)
    {
        // AdjustStreamQuality iterates m_Sessions on the encoder output thread.
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (!m_Initialized) return;

        SessionInfo& info = m_Sessions[session];
        info.framerate = framerate;
        info.forceIDRReqCount = forceIDRReqCount;
        info.lastStatsTime = lastStatsTime;
        info.decoderQueueDepth = decoderQueueDepth;
        info.sendTime = sendTime;
    }

    void QoS::UnregisterSession(transport_common::SessionHandle session)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Sessions.erase(session);
        if (m_Sessions.empty())
        {
            // Reset to defaults when last session disconnects (AMD pattern)
            m_CurrentFps = m_Params.maxFramerate;
            m_CurrentBitrate = m_Params.maxBitrate;
            m_Panic = false;
            if (m_Callback)
            {
                m_Callback->OnQoSFpsChange(m_StreamID, m_Params.maxFramerate);
                if (m_Params.controlsBitrate)
                    m_Callback->OnQoSBitrateChange(m_StreamID, m_Params.maxBitrate);
            }
        }
    }

    void QoS::SetMaxFramerate(float fps)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (fps <= 0.0f) return;
        m_Params.maxFramerate = fps;
        m_Params.minFramerate = (std::min)(m_ConfiguredMinFps, fps);
        // The caller has already put this rate into effect.
        m_CurrentFps = fps;
        m_LastFpsAdjust = HighPrecisionClock();
    }

    void QoS::AdjustFramerate(float targetFps)
    {
        if (targetFps < m_Params.minFramerate) targetFps = m_Params.minFramerate;
        if (targetFps > m_Params.maxFramerate) targetFps = m_Params.maxFramerate;

        if (targetFps != m_CurrentFps)
        {
            m_CurrentFps = targetFps;
            m_LastFpsAdjust = HighPrecisionClock();
            if (m_Callback)
                m_Callback->OnQoSFpsChange(m_StreamID, targetFps);
        }
    }

    void QoS::AdjustBitrate(int64_t targetBitrate)
    {
        if (targetBitrate < m_Params.minBitrate) targetBitrate = m_Params.minBitrate;
        if (targetBitrate > m_Params.maxBitrate) targetBitrate = m_Params.maxBitrate;

        if (targetBitrate != m_CurrentBitrate)
        {
            m_CurrentBitrate = targetBitrate;
            m_LastBitrateAdjust = HighPrecisionClock();
            if (m_Callback)
                m_Callback->OnQoSBitrateChange(m_StreamID, targetBitrate);
        }
    }

} // namespace nsdk::util

// Brings the bandwidth estimate back after a false alarm.
//
// The estimator (rtpgccbwe, Google Congestion Control) answers a delay signal
// with 0.85 x the rate that just arrived. When little arrived because little was
// sent - a display change stops capture for a moment, a loading screen is almost
// empty - it takes "little arrived" for "little fits". Seen live: 31.7 to 3.2
// Mbps during a frame-rate change on a line that carries over 100.
//
// Google's own WebRTC goes back near the earlier rate in that case and believes
// the second drop (goog_cc/probe_controller.cc, ProbeController::RequestProbe).
// Same rule and numbers here. A drop while the stream was filling its rate, or
// with packets lost, is a real one and stands.
//
// Header-only and free of platform code, so it can be tested anywhere.
// MIT License - Copyright (c) 2025 NimbusPlay
#pragma once

#include <algorithm>
#include <cstdint>

namespace nsdk::video
{
    class BandwidthRecovery
    {
    public:
        // Every new estimate. `sentBps`: what the stream really sent in about the
        // last second. `lastPauseMs`: when capture last stood still, 0 = never.
        void OnEstimate(int64_t bps, int64_t sentBps, int64_t lastPauseMs, int64_t nowMs)
        {
            if (bps <= 0) return;
            if (bps >= m_peakBps || nowMs - m_peakMs > kRecoverWithinMs)
            {
                m_peakBps = bps;
                m_peakMs = nowMs;
            }
            if (bps < m_currentBps) m_loweredMs = nowMs;
            m_currentBps = bps;
            if (bps >= static_cast<int64_t>(m_peakBps * kLargeDrop)) return;

            if (m_restartedMs != 0 && nowMs - m_restartedMs < kProofMs)
            {
                // The earlier rate did not hold, so this is what the line carries.
                m_waitMs = (std::min)(m_waitMs * 2, kLongestWaitMs);
                Forget(bps, nowMs);
                return;
            }
            const bool quiet = sentBps < static_cast<int64_t>(m_peakBps * kQuietShare) ||
                               (lastPauseMs != 0 && nowMs - lastPauseMs < kPauseCountsMs);
            if (!quiet)
            {
                Forget(bps, nowMs);
                return;
            }
            if (m_beforeBps == 0) m_droppedMs = nowMs;
            m_beforeBps = (std::max)(m_beforeBps, m_peakBps);
        }

        // A few times a second. The rate to restart the estimator at, or 0.
        int64_t Restart(double lossFraction, int64_t nowMs)
        {
            if (m_restartedMs != 0 && nowMs - m_restartedMs > kLongestWaitMs) m_waitMs = kShortestWaitMs;
            if (m_beforeBps == 0) return 0;
            if (nowMs - m_droppedMs > kRecoverWithinMs)
            {
                m_beforeBps = 0;
                return 0;
            }
            const int64_t target = static_cast<int64_t>(m_beforeBps * kBackTo);
            if (nowMs - m_loweredMs < kSettleMs || lossFraction >= kLossIsReal || target <= m_currentBps ||
                (m_restartedMs != 0 && nowMs - m_restartedMs < m_waitMs))
                return 0;

            m_restartedMs = nowMs;
            Forget(target, nowMs);
            return target;
        }

    private:
        static constexpr double  kLargeDrop = 0.66;
        static constexpr double  kBackTo = 0.85;
        static constexpr double  kLossIsReal = 0.02;       // the estimator's own limit for raising the rate
        static constexpr double  kQuietShare = 0.65;       // sending less than this does not fill the line
        static constexpr int64_t kRecoverWithinMs = 5000;
        static constexpr int64_t kPauseCountsMs = 3000;
        static constexpr int64_t kSettleMs = 300;          // no further drop for this long
        static constexpr int64_t kProofMs = 3000;
        static constexpr int64_t kShortestWaitMs = 5000;
        static constexpr int64_t kLongestWaitMs = 60000;

        void Forget(int64_t bps, int64_t nowMs)
        {
            m_beforeBps = 0;
            m_peakBps = m_currentBps = bps;
            m_peakMs = nowMs;
        }

        int64_t m_currentBps = 0;
        int64_t m_peakBps = 0;      // highest estimate of the last seconds
        int64_t m_peakMs = 0;
        int64_t m_loweredMs = 0;
        int64_t m_beforeBps = 0;    // where to go back to; 0 = nothing to recover
        int64_t m_droppedMs = 0;
        int64_t m_restartedMs = 0;
        int64_t m_waitMs = kShortestWaitMs;
    };
}

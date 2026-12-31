// Encoder target above GStreamer's rtpgccbwe estimate.
//
// rtpgccbwe is Google congestion control: a delay trendline and a loss rule,
// combined by taking the minimum (draft-ietf-rmcat-gcc-02). On overuse it sets
// the estimate to 0.85 times the rate that just arrived. Cloud gaming breaks
// that measurement in two ways that show up on this host:
//
//   * A display-mode change or a still scene sends little, so "little arrived"
//     is the encoder, not the path. One overuse then lands on a few megabits
//     on a line that was carrying tens (str0m#1127, pion/bwe#70). The same
//     shape is documented for GeForce NOW when delay is inserted on an
//     otherwise idle picture.
//   * The browser's decoded frame rate, freezes, and loss see congestion
//     before the delay estimator does. Measured GeForce NOW sessions keep the
//     frame rate by giving up bitrate first; Mamba (arXiv:2308.03643) treats
//     that client picture as its own controller and takes the minimum.
//
// This controller keeps rtpgccbwe as the probe. It changes three decisions:
//
//   * While the send rate is under half the target, or capture just paused,
//     a lower estimate does not move the encoder (application-limited).
//     Severe receiver loss always takes priority over this inference.
//     An increase is still capped at 1.5 times the rate actually sent, which
//     is the GCC rule that stops a still desktop from walking the target up
//     until the next motion burst overruns the path.
//   * When the pipe is full and the estimate craters but loss stays under 2%
//     above the link's own background loss, the encoder takes one 0.85 step
//     instead of the crater. BandwidthRecovery then puts the estimator back
//     if that step does not hold. Background loss is a slow average, capped
//     at 5%, so a Wi-Fi that always loses a few percent is not treated as a
//     new congestion event (the idea behind loss-based bandwidth estimation v2).
//   * Loss above 10%, a run of new freezes, or a decoded frame rate under
//     three quarters of the stream rate together with real loss, cut the
//     target even if the delay estimate has not moved yet. Loss above 10%
//     uses GCC's own factor, 1 - 0.5 * loss, against the measured send
//     rate if the encoder is far below target.
//
// With no send-rate sample the estimate is followed as before, including an
// immediate drop, so a session that has not produced a measured second yet
// still gets out of the way of a small path.
//
// Header-only. MIT License - Copyright (c) 2025 NimbusPlay
#pragma once

#include <algorithm>
#include <cstdint>

namespace nsdk::video
{
    class EnterpriseRateControl
    {
    public:
        enum class Reason : uint8_t
        {
            Follow,
            ApplicationLimited,
            AppLimitedUpCap,
            DelayStep,
            LossDecrease,
            LossHold,
            ClientQuality,
            QualityRestore,
        };

        struct Decision
        {
            bool     hold = false;
            bool     urgent = false;
            int64_t  candidateBps = 0;
            Reason   reason = Reason::Follow;
        };

        struct Sample
        {
            int64_t gccBps = 0;
            int64_t smoothedBps = 0;
            int64_t encoderBps = 0;
            int64_t sentBps = 0;          // 0 = not measured yet
            int64_t floorBps = 0;
            int64_t ceilingBps = 0;
            double  loss = 0.0;           // 0..1
            bool    haveLoss = false;
            bool    freshLoss = true;     // false when GCC reuses an already processed report
            float   clientFps = 0.0f;     // 0 = not reported
            float   streamFps = 0.0f;     // 0 = not known
            int     newFreezes = 0;
            bool    pausedRecently = false;
            // Bits a clean link should spend on this picture. 0 = no preference.
            // A still scene sends almost nothing, and the 1.5×sent cap then
            // strands the encoder far below this rate, so the next motion is
            // blocky and frames get skipped to stay inside the low target.
            int64_t qualityBps = 0;
        };

        void Reset() { m_inherentLoss = 0.0; }

        // A high configured ceiling doesn't mean the encoder can actually
        // reach it. Cut from real traffic, not from an idle probe peak.
        static int64_t LossTarget(int64_t encoder, int64_t sent, double loss, int64_t floor)
        {
            const int64_t base = sent > 0 && sent * 10 < encoder * 7 ? sent : encoder;
            const auto factor = static_cast<int64_t>(1000.0 - 500.0 * (std::min)(1.0, loss));
            return (std::max)(floor, base * factor / 1000);
        }

        Decision Decide(const Sample& in)
        {
            Decision out;
            const int64_t instant = Clamp(in.gccBps, in.floorBps, in.ceilingBps);
            const int64_t smoothed = Clamp(in.smoothedBps, in.floorBps, in.ceilingBps);
            const bool measured = in.sentBps > 0;
            const bool applicationLimited =
                measured && (in.sentBps * 2 < in.encoderBps || in.pausedRecently);

            if (in.haveLoss && in.loss > 0.10f && in.encoderBps > 0)
            {
                const auto cut = in.freshLoss
                    ? LossTarget(in.encoderBps, in.sentBps, in.loss, in.floorBps)
                    : in.encoderBps;
                out.candidateBps = (std::min)(instant, cut);
                out.hold = out.candidateBps >= in.encoderBps;
                out.urgent = !out.hold;
                out.reason = Reason::LossDecrease;
                return out;
            }

            Decision lifted;
            if (QualityLift(in, lifted))
                return lifted;

            if (applicationLimited && instant < in.encoderBps)
            {
                out.hold = true;
                out.candidateBps = in.encoderBps;
                out.reason = Reason::ApplicationLimited;
                return out;
            }

            out.urgent = in.encoderBps > 0 && instant < (in.encoderBps * 3) / 4;
            out.candidateBps = out.urgent ? instant : smoothed;
            out.reason = Reason::Follow;

            if (measured && out.candidateBps > in.encoderBps)
            {
                const int64_t appCap = (std::max)(
                    in.floorBps,
                    static_cast<int64_t>(static_cast<double>(in.sentBps) * 1.5));
                if (out.candidateBps > appCap)
                {
                    out.candidateBps = (std::max)(in.encoderBps, appCap);
                    out.urgent = false;
                    out.reason = Reason::AppLimitedUpCap;
                    if (out.candidateBps == in.encoderBps)
                    {
                        out.hold = true;
                        return out;
                    }
                }
            }

            const bool pipeFull = measured && !applicationLimited &&
                                  in.sentBps * 10 >= in.encoderBps * 7;
            const double congestionLoss = in.haveLoss
                ? (std::max)(0.0, in.loss - m_inherentLoss)
                : 0.0;

            if (pipeFull && in.haveLoss && congestionLoss >= 0.02 &&
                     congestionLoss <= 0.10 && out.candidateBps > in.encoderBps)
            {
                out.candidateBps = in.encoderBps;
                out.urgent = false;
                out.hold = true;
                out.reason = Reason::LossHold;
                Remember(in, pipeFull);
                return out;
            }

            const bool fpsShort = in.streamFps >= 20.0f && in.clientFps > 0.0f &&
                                  in.clientFps < in.streamFps * 0.75f;
            if (pipeFull && (in.newFreezes >= 2 || (fpsShort && congestionLoss > 0.02)))
            {
                const int64_t stepped = Clamp((in.encoderBps * 85) / 100, in.floorBps, in.ceilingBps);
                if (stepped < out.candidateBps)
                {
                    out.candidateBps = stepped;
                    out.reason = Reason::ClientQuality;
                }
            }

            // A full pipe cannot have an acknowledged rate of a few megabits.
            // Take the GCC decrease (0.85 of the rate we were actually sending)
            // and leave the crater for BandwidthRecovery to disprove.
            if (pipeFull && out.urgent && in.haveLoss && congestionLoss < 0.02 &&
                in.newFreezes < 2 && !fpsShort)
            {
                const int64_t stepped = Clamp((in.encoderBps * 85) / 100, in.floorBps, in.ceilingBps);
                if (out.candidateBps < stepped)
                {
                    out.candidateBps = stepped;
                    out.reason = Reason::DelayStep;
                }
            }

            if (in.encoderBps > 0 && out.candidateBps < (in.encoderBps * 3) / 4)
                out.urgent = true;

            Remember(in, pipeFull);
            return out;
        }

    private:
        static int64_t Clamp(int64_t bps, int64_t floor, int64_t ceiling)
        {
            if (ceiling > 0 && bps > ceiling) bps = ceiling;
            if (bps < floor) bps = floor;
            return bps;
        }

        // A clean link that is under the picture's rate. Not used when the
        // pipe is already full and the estimate is falling: that is congestion,
        // and the delay step owns it.
        bool QualityLift(const Sample& in, Decision& out) const
        {
            if (in.qualityBps <= 0 || in.encoderBps <= 0) return false;
            if (!in.haveLoss || in.loss >= 0.02 || in.newFreezes > 0) return false;
            if (in.streamFps >= 20.0f && in.clientFps > 0.0f &&
                in.clientFps < in.streamFps * 0.9f)
                return false;
            const bool room = in.sentBps <= 0 || in.sentBps * 2 < in.encoderBps ||
                              in.gccBps >= in.encoderBps;
            if (!room) return false;
            const int64_t quality = Clamp(in.qualityBps, in.floorBps, in.ceilingBps);
            if (in.encoderBps >= (quality * 85) / 100) return false;
            out.hold = false;
            out.urgent = false;
            out.candidateBps = quality;
            out.reason = Reason::QualityRestore;
            return true;
        }

        void Remember(const Sample& in, bool pipeFull)
        {
            if (!pipeFull || !in.haveLoss || in.newFreezes > 0 || in.loss > 0.08)
                return;
            m_inherentLoss = m_inherentLoss * 0.9 + in.loss * 0.1;
            if (m_inherentLoss > 0.05) m_inherentLoss = 0.05;
        }

        double m_inherentLoss = 0.0;
    };
}

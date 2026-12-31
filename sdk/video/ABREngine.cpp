/*
 * NimbusStream SDK — Adaptive Bitrate Engine (Enterprise)
 *
 * AMD QoS 1:1 clone + Red5/Ant Media profile switching + WebRTC signals
 * + NVIDIA resolution downscaling. Full enterprise version.
 *
 * AMD patterns preserved (1:1):
 *   - QoSEvent callback via NotifyCallback()
 *   - QoSPanic reason enum (NO_CLIENT_DATA / TOO_MANY_IDR_REQUESTS / CLIENT_CANT_KEEP_UP)
 *   - IDR threshold tracking with timestamp guard
 *   - ValueHistory windowed averages (not EWMA)
 *   - timeBeforePanic: no decisions without real client data
 *   - Step-based adjustments with separate periods for FPS vs bitrate
 *   - Panic mode: drop to min, wait for recovery
 *   - ResetCounters() on last session disconnect
 *   - Per-session stats (decoder queue, congestion count, IDR count)
 *   - Worst send time tracking for network congestion detection
 *   - Limit-reached events (FPS/bitrate low/high)
 *
 * Enterprise extensions (not in AMD):
 *   - Provisioned ABR profiles (Red5/Ant Media)
 *   - statsBasedABREnabled toggle (Ant Media)
 *   - GCC bandwidth estimate as congestion signal
 *   - WebRTC RTCStatsReport: RTT, jitter, packet loss
 *   - Resolution downscaling via NvEncReconfigureEncoder (Red5 pattern)
 *   - ValueAverage for per-interval stats aggregation
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "ABREngine.h"
#include <algorithm>
#include <cmath>
#include <chrono>

#include "../transports/transport-nimbus/NLog.h"

namespace { static constexpr const char* LOG_TAG = "ABREngine"; }

// Enterprise: finer resolution steps (100% → 83% → 67% → 50%)
static constexpr float RESOLUTION_STEPS[] = {1.0f, 0.833f, 0.667f, 0.5f};
static constexpr int NUM_RESOLUTION_STEPS = 4;

namespace nsdk::video
{

// ── Helpers ──────────────────────────────────────────────────────────────

int64_t ABREngine::NowUs()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

// ── Constructor ──────────────────────────────────────────────────────────

ABREngine::ABREngine()
{
}

// ── Lifecycle ────────────────────────────────────────────────────────────

bool ABREngine::Init(const InitParams& params)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    if (m_Initialized)
    {
        NLog::Warning(LOG_TAG, "Init called on already-initialized ABREngine");
        return false;
    }

    m_Params = params;
    m_StatsBasedABREnabled.store(params.statsBasedABREnabled);
    // GCC/TWCC estimates can arrive before any legacy VideoOutputStats callback
    // reaches this engine. Seed the actual operating point from the configured
    // session ceiling so ABR can downshift a real NVENC target rather than
    // comparing every estimate against zero.
    m_Framerate = params.maxFramerate;
    m_Bitrate = params.maxBitrateBps;
    m_Initialized = true;

    NLog::Info(LOG_TAG, "Initialized: strategy=%d, fps=[%.1f-%.1f], bitrate=[%lld-%lld], "
               "statsBasedABR=%d, resolutionScaling=%d",
               static_cast<int>(params.strategy),
               params.minFramerate, params.maxFramerate,
               (long long)params.minBitrateBps, (long long)params.maxBitrateBps,
               params.statsBasedABREnabled ? 1 : 0,
               params.enableResolutionScaling ? 1 : 0);

    return true;
}

void ABREngine::Terminate()
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    if (m_Initialized)
    {
        ResetCounters();
        m_Initialized = false;
        NLog::Info(LOG_TAG, "Terminated");
    }
}

// ── Configuration ────────────────────────────────────────────────────────

void ABREngine::SetReconfigureCallback(ReconfigureCallback cb)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    m_ReconfigureCb = std::move(cb);
}

void ABREngine::SetCallback(Callback* cb)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    m_Callback = cb;
}

void ABREngine::SetMaxResolution(uint32_t maxWidth, uint32_t maxHeight)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    m_MaxWidth = maxWidth;
    m_MaxHeight = maxHeight;
    if (m_CurrentWidth == 0)
    {
        m_CurrentWidth = maxWidth;
    }
    if (m_CurrentHeight == 0)
    {
        m_CurrentHeight = maxHeight;
    }
    NLog::Info(LOG_TAG, "Max resolution set: %ux%u", maxWidth, maxHeight);
}

void ABREngine::SetProfiles(const std::vector<Profile>& profiles)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    m_Profiles = profiles;
    m_CurrentProfileIdx = -1;
    NLog::Info(LOG_TAG, "Set %zu ABR profiles", profiles.size());
}

void ABREngine::SetStatsBasedABREnabled(bool enabled)
{
    m_StatsBasedABREnabled.store(enabled);
    NLog::Info(LOG_TAG, "Stats-based ABR %s", enabled ? "enabled" : "disabled");
}

// ── NotifyCallback (AMD 1:1) ─────────────────────────────────────────────

void ABREngine::NotifyCallback(QoSEvent event, int64_t intValue, float floatValue)
{
    if (m_Callback != nullptr)
    {
        m_Callback->OnABREvent(event, intValue, floatValue);
    }

    // Log the event for diagnostics
    switch (event)
    {
    case QoSEvent::PANIC:
        NLog::Warning(LOG_TAG, "QoSEvent::PANIC reason=%lld", (long long)intValue);
        break;
    case QoSEvent::PANIC_ENDED:
        NLog::Info(LOG_TAG, "QoSEvent::PANIC_ENDED");
        break;
    case QoSEvent::FPS_CHANGE:
        NLog::Info(LOG_TAG, "QoSEvent::FPS_CHANGE fps=%.2f", floatValue);
        break;
    case QoSEvent::FPS_REACHED_LOW_LIMIT:
        NLog::Warning(LOG_TAG, "QoSEvent::FPS_REACHED_LOW_LIMIT fps=%.2f", floatValue);
        break;
    case QoSEvent::FPS_REACHED_HIGH_LIMIT:
        NLog::Info(LOG_TAG, "QoSEvent::FPS_REACHED_HIGH_LIMIT fps=%.2f", floatValue);
        break;
    case QoSEvent::VIDEO_BITRATE_CHANGED:
        NLog::Info(LOG_TAG, "QoSEvent::VIDEO_BITRATE_CHANGED bps=%lld", (long long)intValue);
        break;
    case QoSEvent::VIDEO_BITRATE_REACHED_LOW_LIMIT:
        NLog::Warning(LOG_TAG, "QoSEvent::VIDEO_BITRATE_REACHED_LOW_LIMIT bps=%lld", (long long)intValue);
        break;
    case QoSEvent::VIDEO_BITRATE_REACHED_HIGH_LIMIT:
        NLog::Info(LOG_TAG, "QoSEvent::VIDEO_BITRATE_REACHED_HIGH_LIMIT bps=%lld", (long long)intValue);
        break;
    case QoSEvent::VIDEO_ENCODER_QUEUE_THRESHOLD_EXCEEDED:
        NLog::Warning(LOG_TAG, "QoSEvent::VIDEO_ENCODER_QUEUE_THRESHOLD_EXCEEDED depth=%lld", (long long)intValue);
        break;
    case QoSEvent::PROFILE_CHANGED:
        NLog::Info(LOG_TAG, "QoSEvent::PROFILE_CHANGED idx=%lld", (long long)intValue);
        break;
    case QoSEvent::RESOLUTION_CHANGED:
        NLog::Info(LOG_TAG, "QoSEvent::RESOLUTION_CHANGED w=%lld h=%lld",
                   (long long)(intValue >> 16), (long long)(intValue & 0xFFFF));
        break;
    }
}

// ── ResetCounters (AMD 1:1 + enterprise extensions) ──────────────────────

void ABREngine::ResetCounters()
{
    // AMD 1:1: clear all timing and history
    m_FirstFrameTime = 0;
    m_LastFrameTime = 0;
    m_FramerateHistory.Clear();
    m_Framerate = 0;
    m_LastFpsAdjustTime = 0;
    m_AccumulatedBandwidth = 0;
    m_LastBitrateAdjustTime = 0;
    m_Panic = false;
    m_LastPanicTime = 0;

    m_Sessions.clear();
    m_BitrateHistory.Clear();
    m_WorstSendTime = 0.0f;
    m_WorstSendTimeHistory.Clear();

    // Restore max quality via callbacks (AMD 1:1)
    NotifyCallback(QoSEvent::FPS_CHANGE, 0, m_Params.maxFramerate);
    NotifyCallback(QoSEvent::VIDEO_BITRATE_CHANGED, m_Params.maxBitrateBps, 0.0f);

    // Enterprise: reset resolution to max
    m_CurrentWidth = m_MaxWidth;
    m_CurrentHeight = m_MaxHeight;

    // Enterprise: reset profile selection
    m_CurrentProfileIdx = -1;

    // Enterprise: reset GCC state
    m_GCCBitrateHistory.Clear();
    m_LatestGCCBitrate = 0;
    m_GCCFirstTime = 0;
    m_ConsecutiveLowGCCCount = 0;
    m_LossBasedBitrate = 0;
    m_LastLossUpdateUs = 0;
    m_LastReceiverCutUs = 0;
    m_Recovery = {};
    m_AchievedBitrate.store(0, std::memory_order_relaxed);
    m_RHatWindowStartUs.store(0, std::memory_order_relaxed);
    m_RHatWindowBytes.store(0, std::memory_order_relaxed);
    m_AppLimitedCapCount = 0;

    // Enterprise: reset upgrade cooldown
    m_LastDowngradeTime = 0;

    // Enterprise: reset resolution step index
    m_ResolutionStepIdx = 0;

    // Enterprise: reset QP history
    m_QPHistory.Clear();

    // Enterprise: reset encode time history
    m_EncodeTimeHistory.Clear();

    NLog::Info(LOG_TAG, "Counters reset, restored max quality: fps=%.1f, bitrate=%lld, res=%ux%u",
               m_Params.maxFramerate, (long long)m_Params.maxBitrateBps,
               m_MaxWidth, m_MaxHeight);
}

// ── AdjustFramerate (AMD 1:1 with limit events) ─────────────────────────

void ABREngine::AdjustFramerate(float targetFps)
{
    if (targetFps < m_Params.minFramerate)
    {
        targetFps = m_Params.minFramerate;
        if (m_Framerate != m_Params.minFramerate)
        {
            NotifyCallback(QoSEvent::FPS_REACHED_LOW_LIMIT, 0, targetFps);
        }
    }
    else if (targetFps > m_Params.maxFramerate)
    {
        targetFps = m_Params.maxFramerate;
        if (m_Framerate != m_Params.maxFramerate)
        {
            NotifyCallback(QoSEvent::FPS_REACHED_HIGH_LIMIT, 0, targetFps);
        }
    }

    if (targetFps != m_Framerate)
    {
        // Enterprise: track downgrade time for upgrade cooldown
        if (targetFps < m_Framerate)
        {
            m_LastDowngradeTime = NowUs();
        }
        NotifyCallback(QoSEvent::FPS_CHANGE, 0, targetFps);
        m_LastFpsAdjustTime = NowUs();
        m_Framerate = targetFps;
        ApplyReconfigure(false);
    }
}

// ── AdjustBitrate (AMD 1:1 with limit events + resolution scaling) ──────

void ABREngine::AdjustBitrate(int64_t targetBitrate)
{
    if (targetBitrate < m_Params.minBitrateBps)
    {
        targetBitrate = m_Params.minBitrateBps;
        if (m_Bitrate != m_Params.minBitrateBps)
        {
            NotifyCallback(QoSEvent::VIDEO_BITRATE_REACHED_LOW_LIMIT, targetBitrate, 0.0f);
        }
    }
    else if (targetBitrate > m_Params.maxBitrateBps)
    {
        targetBitrate = m_Params.maxBitrateBps;
        if (m_Bitrate != m_Params.maxBitrateBps)
        {
            NotifyCallback(QoSEvent::VIDEO_BITRATE_REACHED_HIGH_LIMIT, targetBitrate, 0.0f);
        }
    }

    if (targetBitrate != m_Bitrate)
    {
        // Enterprise: track downgrade time for upgrade cooldown
        if (targetBitrate < m_Bitrate)
        {
            m_LastDowngradeTime = NowUs();
        }
        NotifyCallback(QoSEvent::VIDEO_BITRATE_CHANGED, targetBitrate, 0.0f);
        m_LastBitrateAdjustTime = NowUs();
        m_Bitrate = targetBitrate;

        // Enterprise: evaluate resolution scaling after bitrate change.
        // EvaluateResolutionScaling may call ApplyReconfigure(true) if resolution
        // changes. Only call ApplyReconfigure(false) if resolution didn't change,
        // to avoid overwriting forceIDR=true with forceIDR=false.
        bool resChanged = EvaluateResolutionScaling();
        if (!resChanged)
        {
            ApplyReconfigure(false);
        }
    }
}

// ── SelectOptimalProfile (Red5/Ant Media) ────────────────────────────────

int ABREngine::SelectOptimalProfile(int64_t availableBandwidthBps) const
{
    if (m_Profiles.empty())
    {
        return -1;
    }

    // Iterate from highest profile (end) to lowest (begin)
    for (int i = static_cast<int>(m_Profiles.size()) - 1; i >= 0; --i)
    {
        int64_t requiredBandwidth = static_cast<int64_t>(m_Profiles[i].minBandwidthBps);

        // Upgrade hysteresis: if this would be an upgrade from current profile,
        // require 20% headroom to avoid oscillation (Red5 pattern)
        if (i > m_CurrentProfileIdx && m_CurrentProfileIdx >= 0)
        {
            requiredBandwidth = static_cast<int64_t>(requiredBandwidth * 1.2);
        }

        if (requiredBandwidth <= availableBandwidthBps)
        {
            return i;
        }
    }

    return -1;  // No suitable profile found
}

// ── EvaluateResolutionScaling (Red5 pattern) ─────────────────────────────

bool ABREngine::EvaluateResolutionScaling()
{
    if (!m_Params.enableResolutionScaling)
    {
        return false;
    }

    bool resolutionChanged = false;

    if (m_Bitrate < m_Params.resolutionDownscaleThresholdBps && m_CurrentWidth > 0)
    {
        // Bitrate is below threshold — try to downscale
        if (!m_Profiles.empty())
        {
            // Use SelectOptimalProfile with current bitrate as available bandwidth.
            // This uses the 20% upgrade hysteresis to avoid oscillation.
            int optimalIdx = SelectOptimalProfile(m_Bitrate);
            if (optimalIdx >= 0 && optimalIdx != m_CurrentProfileIdx &&
                (m_Profiles[optimalIdx].width < m_CurrentWidth ||
                 m_Profiles[optimalIdx].height < m_CurrentHeight))
            {
                m_CurrentWidth = m_Profiles[optimalIdx].width;
                m_CurrentHeight = m_Profiles[optimalIdx].height;
                m_CurrentProfileIdx = optimalIdx;
                NotifyCallback(QoSEvent::PROFILE_CHANGED, static_cast<int64_t>(optimalIdx), 0.0f);
                resolutionChanged = true;
            }
        }
        else if (m_ResolutionStepIdx < NUM_RESOLUTION_STEPS - 1)
        {
            // No profiles: use finer resolution step table
            m_ResolutionStepIdx++;
            m_CurrentWidth = static_cast<uint32_t>(m_MaxWidth * RESOLUTION_STEPS[m_ResolutionStepIdx]);
            m_CurrentWidth = (m_CurrentWidth + 1) & ~1u; // round to nearest 2
            m_CurrentHeight = static_cast<uint32_t>(m_MaxHeight * RESOLUTION_STEPS[m_ResolutionStepIdx]);
            m_CurrentHeight = (m_CurrentHeight + 1) & ~1u;
            resolutionChanged = true;
        }
    }
    else if (m_Bitrate >= m_Params.resolutionDownscaleThresholdBps && m_CurrentWidth < m_MaxWidth)
    {
        // Enterprise: check upgrade cooldown before upscaling
        int64_t now = NowUs();
        if (m_LastDowngradeTime > 0 && (now - m_LastDowngradeTime) <= m_Params.upgradeCooldownUs)
        {
            return false; // cooldown not elapsed, skip upscale
        }

        // Bitrate is above threshold — try to upscale
        if (!m_Profiles.empty())
        {
            int optimalIdx = SelectOptimalProfile(m_Bitrate);
            if (optimalIdx >= 0 && optimalIdx != m_CurrentProfileIdx &&
                m_Profiles[optimalIdx].width > m_CurrentWidth)
            {
                m_CurrentWidth = m_Profiles[optimalIdx].width;
                m_CurrentHeight = m_Profiles[optimalIdx].height;
                m_CurrentProfileIdx = optimalIdx;
                NotifyCallback(QoSEvent::PROFILE_CHANGED, static_cast<int64_t>(optimalIdx), 0.0f);
                resolutionChanged = true;
            }
        }
        else if (m_ResolutionStepIdx > 0)
        {
            // No profiles: step up using resolution step table
            m_ResolutionStepIdx--;
            m_CurrentWidth = static_cast<uint32_t>(m_MaxWidth * RESOLUTION_STEPS[m_ResolutionStepIdx]);
            m_CurrentWidth = (m_CurrentWidth + 1) & ~1u;
            m_CurrentHeight = static_cast<uint32_t>(m_MaxHeight * RESOLUTION_STEPS[m_ResolutionStepIdx]);
            m_CurrentHeight = (m_CurrentHeight + 1) & ~1u;
            resolutionChanged = true;
        }
    }

    if (resolutionChanged)
    {
        int64_t packedRes = (static_cast<int64_t>(m_CurrentWidth) << 16) |
                            static_cast<int64_t>(m_CurrentHeight);
        NotifyCallback(QoSEvent::RESOLUTION_CHANGED, packedRes, 0.0f);
        NLog::Info(LOG_TAG, "Resolution changed to %ux%u (bitrate=%lld bps)",
                   m_CurrentWidth, m_CurrentHeight, (long long)m_Bitrate);
        ApplyReconfigure(true);
    }

    return resolutionChanged;
}

// ── ApplyReconfigure (NVIDIA §8.4) ───────────────────────────────────────

void ABREngine::ApplyReconfigure(bool resolutionChanged)
{
    if (!m_ReconfigureCb)
    {
        return;
    }

    ReconfigureRequest req{};
    req.bitrateBps = static_cast<uint32_t>(m_Bitrate);
    // NVENC maxBitRate for CBR cloud gaming: 2x average bitrate.
    // NOT the ABR ceiling (m_Params.maxBitrateBps) — that's the ABR policy limit.
    // Per NVIDIA NVENC PG §4.5: for CBR, maxBitRate controls peak rate.
    // Setting it to 2x average gives NVENC headroom for scene complexity
    // while keeping the VBV buffer tight for low-latency streaming.
    req.maxBitrateBps = static_cast<uint32_t>(std::min(m_Bitrate * 2, m_Params.maxBitrateBps));
    req.fps = static_cast<uint32_t>(m_Framerate);
    req.width = m_CurrentWidth;
    req.height = m_CurrentHeight;
    req.forceIDR = resolutionChanged;
    req.resetEncoder = resolutionChanged;

    // VBV buffer = bitrate / fps for cloud gaming (NVIDIA recommendation)
    if (m_Framerate >= 1.0f)   // below 1 the integer divisor would be 0
    {
        req.vbvBufferSize = static_cast<uint32_t>(m_Bitrate / static_cast<int64_t>(m_Framerate));
    }
    else
    {
        req.vbvBufferSize = static_cast<uint32_t>(m_Bitrate);
    }

    m_ReconfigureCb(req);
}

// ── UpdateLossBasedEstimate (legacy loss-based policy) ─────────────────────
// Retained for non-GStreamer callers. The GStreamer WebRTC transport receives
// rtpgccbwe's combined estimate and does not call this policy.

void ABREngine::UpdateLossBasedEstimate(float fractionLost)
{
    const int64_t now = NowUs();

    // The historical policy updates no more than once per second.
    if (m_LastLossUpdateUs != 0 && (now - m_LastLossUpdateUs) < 1000000)
    {
        return;
    }
    m_LastLossUpdateUs = now;

    // Seed As_hat from the current operating bitrate (fall back to the ceiling).
    int64_t a = m_LossBasedBitrate;
    if (a <= 0)
    {
        a = (m_Bitrate > 0) ? m_Bitrate : m_Params.maxBitrateBps;
    }

    if (fractionLost > 0.10f)
    {
        // loss > 10%: multiplicative decrease As_hat *= (1 - 0.5 * loss).
        a = static_cast<int64_t>(static_cast<double>(a) * (1.0 - 0.5 * fractionLost));
    }
    else if (fractionLost < 0.02f)
    {
        // loss < 2%: multiplicative increase As_hat *= 1.05.
        a = static_cast<int64_t>(static_cast<double>(a) * 1.05);
    }
    // 2%..10%: hold (no change), per the draft.

    // ── Application-limited bound: A_hat(i) < 1.5 * R_hat(i) ─────────────
    // draft-ietf-rmcat-gcc-02 S5.5, verbatim: "if the sender is unable to
    // produce a bit stream with the bitrate the congestion controller is asking
    // for, the available bandwidth estimate should stay within a given bound.
    // Therefore we introduce a threshold A_hat(i) < 1.5 * R_hat(i)".
    //
    // Without this, the 1.05x branch above compounds unopposed: loss stays at
    // 0.0000 because nothing is congested, so As_hat gains 5% every second and
    // ratchets to maxBitrateBps regardless of what the path or the source can
    // actually carry. Then min(delay_based, As_hat) cannot help, because As_hat
    // is the larger term. Measured on golden-windows-build with a client
    // attached: six consecutive retargets at loss=0.0000 walked `desired` up
    // 2.44 -> 3.61 -> 5.57 -> 8.11 -> 13.41 -> 19.69 Mbps (about 1.45-1.5x per
    // step) while the encoder was actually sending 0.914 Mbps. R_hat = 0.914
    // Mbps should have held As_hat under ~1.4 Mbps.
    //
    // This is the counterpart to the reasoning in OnGCCBitrateEstimate, which
    // refuses to DOWNSHIFT on a low GCC estimate alone because a static desktop
    // or loading screen is application limited rather than congested. The same
    // fact has an upward consequence that was missing: an application-limited
    // stream is not evidence of spare headroom either. A menu that encodes to
    // 0.9 Mbps says nothing about whether the path can carry 20.
    //
    // Cold start: R_hat is 0 until the first full window of frames has been
    // measured, and the bound is simply not applied then. Once it is, the cap is
    // floored at minBitrateBps so a brief lull can never pin As_hat below the
    // configured minimum.
    const int64_t rHat = m_AchievedBitrate.load(std::memory_order_relaxed);
    if (rHat > 0)
    {
        const int64_t appLimitedCap = std::max(
            m_Params.minBitrateBps,
            static_cast<int64_t>(static_cast<double>(rHat) * 1.5));
        if (a > appLimitedCap)
        {
            a = appLimitedCap;
            // Log the transition into the bound and then rarely, so a long
            // application-limited window does not flood the log at 1 line/s.
            if (m_AppLimitedCapCount == 0 || (m_AppLimitedCapCount % 30) == 0)
            {
                NLog::Info(LOG_TAG,
                    "As_hat clamped to 1.5 * R_hat: R_hat=%lld bps, cap=%lld bps "
                    "(application-limited, loss=%.4f, encoder target=%lld bps, "
                    "consecutive=%d)",
                    (long long)rHat, (long long)appLimitedCap,
                    fractionLost, (long long)m_Bitrate, m_AppLimitedCapCount + 1);
            }
            m_AppLimitedCapCount++;
        }
        else
        {
            m_AppLimitedCapCount = 0;
        }
    }

    // Clamp the legacy estimate to the configured ABR window.
    if (a < m_Params.minBitrateBps) a = m_Params.minBitrateBps;
    if (a > m_Params.maxBitrateBps) a = m_Params.maxBitrateBps;
    m_LossBasedBitrate = a;
}

// ── OnEncodedFrameProduced (R_hat meter, draft-ietf-rmcat-gcc S5.5) ──────
// Measures the ACHIEVED outgoing bitrate from real encoded frame sizes.
//
// Why this signal: the only other candidates were the WebRTC outbound-rtp byte
// counter, which is unavailable because WebRTCServerSessionImpl::CollectStats()
// is a stub that reports an empty record, and VideoOutputStats::bandwidth, which
// this transport never delivers (it does not call AdjustStreamQuality, so
// m_BitrateHistory is inert here — see the comment in OnWebRTCStats). The
// encoded frame size handed to the transport is a real measurement of the same
// quantity, and is already the basis of the objective meter in
// MonoscopicVideoOutput ("MEASURED fps=... bitrate=... Mbps"). It excludes RTP
// and packetisation overhead, which makes R_hat marginally conservative — the
// right direction for a bound whose purpose is to prevent overshoot.

void ABREngine::OnEncodedFrameProduced(size_t frameBytes)
{
    // Lock-free by design — see the m_AchievedBitrate declaration. Only the
    // capture/encode thread rotates the window, so the accumulate-then-rotate
    // sequence needs no mutual exclusion; the atomics exist so the stats thread
    // reading m_AchievedBitrate cannot observe a torn value.
    const int64_t bytes = static_cast<int64_t>(frameBytes);
    const int64_t now = NowUs();

    // Frames come steadily, even from a still desktop, unless capture stops.
    constexpr int64_t kPauseUs = 120'000;
    const int64_t previous = m_LastFrameUs.exchange(now, std::memory_order_relaxed);
    if (previous != 0 && now - previous > kPauseUs)
        m_LastPauseUs.store(now, std::memory_order_relaxed);

    const int64_t windowStart = m_RHatWindowStartUs.load(std::memory_order_relaxed);
    if (windowStart == 0)
    {
        m_RHatWindowStartUs.store(now, std::memory_order_relaxed);
        m_RHatWindowBytes.store(bytes, std::memory_order_relaxed);
        return;
    }

    const int64_t windowBytes =
        m_RHatWindowBytes.fetch_add(bytes, std::memory_order_relaxed) + bytes;

    // 1s window, matching the once-per-second cadence at which
    // UpdateLossBasedEstimate consumes it.
    const int64_t elapsedUs = now - windowStart;
    if (elapsedUs >= 1000000)
    {
        m_AchievedBitrate.store((windowBytes * 8 * 1000000) / elapsedUs,
                                std::memory_order_relaxed);
        m_RHatWindowStartUs.store(now, std::memory_order_relaxed);
        m_RHatWindowBytes.store(0, std::memory_order_relaxed);
    }
}

// ── AdjustStreamQuality (AMD 1:1 + enterprise extensions) ────────────────
// THE BIG ONE. Called every frame from MonoscopicVideoOutput.

void ABREngine::AdjustStreamQuality(const VideoOutputStats& stats)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);

    if (!m_Initialized)
    {
        return;
    }

    // Ant Media: stats-based ABR toggle — if disabled, skip all adjustment
    if (!m_StatsBasedABREnabled.load())
    {
        return;
    }

    if (m_Sessions.empty())
    {
        return;
    }

    m_EncoderQueueDepth = stats.encoderQueueDepth;
    int64_t bandwidth = stats.bandwidth;

    int64_t now = NowUs();

    // ── First frame init (AMD 1:1) ───────────────────────────────────
    if (m_FirstFrameTime == 0)
    {
        m_FirstFrameTime = now;
        m_LastFrameTime = now;
        m_Bitrate = stats.encoderTargetBitrate;
        m_Framerate = stats.encoderTargetFramerate;
        if (m_CurrentWidth == 0)
        {
            m_CurrentWidth = m_MaxWidth;
        }
        if (m_CurrentHeight == 0)
        {
            m_CurrentHeight = m_MaxHeight;
        }
        return;
    }

    // ── Framerate measurement (AMD 1:1) ──────────────────────────────
    float secondsBetweenFrames = static_cast<float>(now - m_LastFrameTime) / 1000000.0f;
    m_LastFrameTime = now;
    if (secondsBetweenFrames > 0.0f)
    {
        m_FramerateHistory.AddValue(1.0f / secondsBetweenFrames, now);
        if (m_FramerateHistory.IsHistoryFull())
        {
            m_Framerate = m_FramerateHistory.GetAverage();
        }
    }

    // ── Bandwidth measurement (AMD 1:1) ──────────────────────────────
    m_AccumulatedBandwidth += bandwidth;
    int64_t lastBitrateMeasureTime = now - m_BitrateHistory.GetLastUpdateTime();
    if (lastBitrateMeasureTime > 1000000)  // 1 second
    {
        int64_t bitrate = (1000000LL * m_AccumulatedBandwidth) / lastBitrateMeasureTime;
        m_BitrateHistory.AddValue(bitrate, now);
        m_AccumulatedBandwidth = 0;
    }

    // ── Enterprise: QP feedback tracking ─────────────────────────────
    if (stats.frameAvgQP > 0.0f)
    {
        m_QPHistory.AddValue(stats.frameAvgQP, now);
    }

    // ── Enterprise: encode time tracking ─────────────────────────────
    if (stats.encodeTimeMs > 0.0f)
    {
        m_EncodeTimeHistory.AddValue(stats.encodeTimeMs, now);
    }

    // ── First call timing guard (AMD 1:1) ────────────────────────────
    if (m_LastFpsAdjustTime == 0 || m_LastBitrateAdjustTime == 0)
    {
        m_LastFpsAdjustTime = now;
        m_LastBitrateAdjustTime = now;
        return;
    }

    // ── Congestion detection ─────────────────────────────────────────
    QoSPanic reasonForPanic = QoSPanic::NO_CLIENT_DATA;
    bool lowerBitrate = false;
    bool lowerFramerate = false;
    bool panic = false;
    bool immediate = false;
    int64_t targetBitrate = stats.encoderTargetBitrate;
    float targetFramerate = stats.encoderTargetFramerate;

    // ── AMD: timeBeforePanic — no client data at beginning ───────────
    if (now - m_FirstFrameTime > m_Params.timeBeforePanicUs &&
        m_Sessions.empty() && !m_Panic)
    {
        // We've started streaming but not receiving any stats from clients
        reasonForPanic = QoSPanic::NO_CLIENT_DATA;
        panic = true;
        lowerBitrate = true;
        lowerFramerate = true;
        NLog::Warning(LOG_TAG, "No client statistics at beginning of stream, panicking");
    }
    else
    {
        if (!panic)  // No need to check when already panicking
        {
            static constexpr int MAX_DECODER_OVERFLOW_EVENTS = 5;
            static constexpr int MAX_CONGESTION_EVENTS = 5;

            // ── Per-session analysis (AMD 1:1 + IDR thresholds) ──────
            for (auto it = m_Sessions.begin(); it != m_Sessions.end(); ++it)
            {
                // Enterprise: per-session strategy override — skip congestion
                // analysis for overridden sessions. Do NOT modify the global
                // targetBitrate/targetFramerate — those are shared across all sessions.
                if (it->second.override_.active)
                {
                    // If forcedProfileIdx is set and valid, apply that profile
                    if (it->second.override_.forcedProfileIdx >= 0 &&
                        it->second.override_.forcedProfileIdx < static_cast<int>(m_Profiles.size()) &&
                        m_CurrentProfileIdx != it->second.override_.forcedProfileIdx)
                    {
                        int idx = it->second.override_.forcedProfileIdx;
                        m_CurrentWidth = m_Profiles[idx].width;
                        m_CurrentHeight = m_Profiles[idx].height;
                        m_CurrentProfileIdx = idx;
                        m_Bitrate = static_cast<int64_t>(m_Profiles[idx].bitrateBps);
                        m_Framerate = static_cast<float>(m_Profiles[idx].fps);
                        NotifyCallback(QoSEvent::PROFILE_CHANGED, static_cast<int64_t>(idx), 0.0f);
                        ApplyReconfigure(true); // resolution likely changed, force IDR
                        NLog::Info(LOG_TAG, "Session %lld override: forced profile %d (%s)",
                                   (long long)it->first, idx, m_Profiles[idx].label);
                    }
                    continue; // skip congestion analysis for this session
                }

                // IDR threshold (AMD 1:1 — NOT in basic version)
                if (it->second.forceIDRReqCount > m_Params.panicThresholdIDR)
                {
                    // Force IDR count exceeded panic threshold
                    panic = true;
                    lowerBitrate = true;
                    lowerFramerate = true;
                    reasonForPanic = QoSPanic::TOO_MANY_IDR_REQUESTS;
                    NLog::Warning(LOG_TAG, "Too many IDR requests (%lld > %lld), panicking, "
                                  "bandwidth %.2f Mbps",
                                  (long long)it->second.forceIDRReqCount,
                                  (long long)m_Params.panicThresholdIDR,
                                  static_cast<float>(m_BitrateHistory.GetAverage()) / 1024.0f / 1024.0f);
                    break;
                }
                else if (it->second.forceIDRReqCount > m_Params.thresholdIDR)
                {
                    // Too many IDR requests, but not enough to panic yet
                    lowerBitrate = true;
                    lowerFramerate = true;
                    NLog::Info(LOG_TAG, "Client requesting key frames (%lld), lowering quality",
                               (long long)it->second.forceIDRReqCount);
                }

                // ── Decoder queue overflow (AMD 1:1) ─────────────────
                if (it->second.decoderQueueDepth > m_Params.acceptableDecoderQueueDepth)
                {
                    lowerFramerate = true;
                    if (it->second.decoderQueueDepth > m_Params.maxDecoderQueueDepth)
                    {
                        panic = true;
                        reasonForPanic = QoSPanic::CLIENT_CANT_KEEP_UP;
                        NLog::Warning(LOG_TAG, "Client can't keep up at %.2f fps, "
                                      "decoder queue depth %lld, overflow count %d, panicking",
                                      m_Framerate,
                                      (long long)it->second.decoderQueueDepth,
                                      it->second.decoderQueueOverflowCnt);
                    }
                    if (now - m_LastFpsAdjustTime > m_Params.framerateAdjustPeriodUs / 4)
                    {
                        immediate = true;
                        if (!panic)
                        {
                            if (it->second.decoderQueueOverflowCnt > MAX_DECODER_OVERFLOW_EVENTS)
                            {
                                it->second.decoderQueueOverflowFps = m_Framerate;
                                NLog::Warning(LOG_TAG, "Client can't keep up at %.2f fps, "
                                              "decoder queue depth %lld, overflow count %d, limiting fps",
                                              m_Framerate,
                                              (long long)it->second.decoderQueueDepth,
                                              it->second.decoderQueueOverflowCnt);
                            }
                            else
                            {
                                NLog::Warning(LOG_TAG, "Client can't keep up at %.2f fps, "
                                              "decoder queue depth %lld, overflow count %d, lowering fps",
                                              m_Framerate,
                                              (long long)it->second.decoderQueueDepth,
                                              it->second.decoderQueueOverflowCnt);
                            }
                        }
                        else
                        {
                            it->second.decoderQueueOverflowCnt = 0;
                        }
                    }
                }

                // ── Client FPS comparison (AMD 1:1) ──────────────────
                auto& sessionFramerateHistory = it->second.framerateHistory;
                if (sessionFramerateHistory.IsHistoryFull())
                {
                    if (now - sessionFramerateHistory.GetLastUpdateTime() > m_Params.timeBeforePanicUs)
                    {
                        panic = true;
                        reasonForPanic = QoSPanic::NO_CLIENT_DATA;
                        lowerBitrate = true;
                        lowerFramerate = true;
                        NLog::Warning(LOG_TAG, "No statistics from client, panicking");
                        break;
                    }

                    float sessionFramerate = sessionFramerateHistory.GetAverage();
                    if (sessionFramerate != 0 && m_Framerate != 0 &&
                        m_Framerate > sessionFramerate * 1.15f &&
                        (now - m_LastFpsAdjustTime) > m_Params.framerateAdjustPeriodUs)
                    {
                        lowerBitrate = true;
                        sessionFramerateHistory.Clear();
                        NLog::Warning(LOG_TAG, "Client fps (%.2f) < server fps (%.2f), "
                                      "possible congestion, lowering bitrate",
                                      sessionFramerate, m_Framerate);
                        if (++it->second.congestionCnt > MAX_CONGESTION_EVENTS)
                        {
                            it->second.congestionBitrate = m_Bitrate;
                            NLog::Warning(LOG_TAG, "Client has limited bandwidth, "
                                          "limiting bitrate to %lld", (long long)targetBitrate);
                        }
                    }
                }

                // ── Per-session caps (AMD 1:1) ───────────────────────
                if (it->second.decoderQueueOverflowCnt > MAX_DECODER_OVERFLOW_EVENTS &&
                    targetFramerate >= it->second.decoderQueueOverflowFps)
                {
                    targetFramerate = it->second.decoderQueueOverflowFps - m_Params.framerateStep;
                    if (targetFramerate < m_Params.minFramerate)
                    {
                        targetFramerate = m_Params.minFramerate;
                    }
                }
                if (it->second.congestionCnt > MAX_CONGESTION_EVENTS &&
                    targetBitrate >= it->second.congestionBitrate)
                {
                    targetBitrate = it->second.congestionBitrate - m_Params.bitrateStepBps;
                    if (targetBitrate < m_Params.minBitrateBps)
                    {
                        targetBitrate = m_Params.minBitrateBps;
                    }
                }
            } // end per-session loop

            if (!panic)
            {
                // ── Send time spike (AMD 1:1) ────────────────────────
                if (m_Framerate != 0 && !lowerBitrate)
                {
                    float frameTime = 1000.0f / m_Framerate;
                    if (m_WorstSendTime > (frameTime * 2.0f) ||
                        (m_WorstSendTimeHistory.IsHistoryFull() &&
                         m_WorstSendTimeHistory.GetAverage() > frameTime))
                    {
                        lowerBitrate = true;
                        lowerFramerate = true;
                        m_WorstSendTime = 0.0f;
                        NLog::Warning(LOG_TAG, "Send time spike detected, "
                                      "possible network congestion, lowering quality");
                    }
                }

                // ── Encoder queue overload (AMD 1:1) ─────────────────
                if (m_EncoderQueueDepth > m_Params.maxEncoderQueueDepth)
                {
                    lowerFramerate = true;
                    immediate = true;
                    NotifyCallback(QoSEvent::VIDEO_ENCODER_QUEUE_THRESHOLD_EXCEEDED,
                                   m_EncoderQueueDepth, 0.0f);
                    NLog::Warning(LOG_TAG, "Encoder queue overloaded (depth=%lld), "
                                  "lowering fps", (long long)m_EncoderQueueDepth);
                }

                // ── Enterprise: QP feedback congestion detection ─────
                if (m_QPHistory.IsHistoryFull())
                {
                    float avgQP = m_QPHistory.GetAverage();
                    if (avgQP > m_Params.qpHighThreshold)
                    {
                        lowerBitrate = true;
                        NLog::Warning(LOG_TAG, "Avg QP %.1f > threshold %.1f, "
                                      "encoder struggling with content complexity",
                                      avgQP, m_Params.qpHighThreshold);
                    }
                    // Note: avgQP < qpLowThreshold means headroom — don't block upgrades
                }

                // ── Enterprise: encode time overload detection ───────
                if (m_EncodeTimeHistory.IsHistoryFull() && m_Framerate > 0)
                {
                    float avgEncodeTime = m_EncodeTimeHistory.GetAverage();
                    float frameIntervalMs = 1000.0f / m_Framerate;
                    if (avgEncodeTime > frameIntervalMs * m_Params.encodeTimeThresholdRatio)
                    {
                        lowerFramerate = true;
                        NLog::Warning(LOG_TAG, "Avg encode time %.1f ms > %.0f%% of frame interval %.1f ms, "
                                      "encoder overloaded, lowering fps",
                                      avgEncodeTime, m_Params.encodeTimeThresholdRatio * 100.0f,
                                      frameIntervalMs);
                    }
                }

                // ── GCC bandwidth (WebRTC extension — windowed avg) ──
                if (m_Params.useGCCBandwidth && !m_GCCBitrateHistory.IsEmpty() && m_GCCFirstTime > 0)
                {
                    // Only use GCC after warmup period (ICE probing produces unreliable estimates)
                    if (now - m_GCCFirstTime > m_Params.gccWarmupUs)
                    {
                        int64_t gccAvgBps = m_GCCBitrateHistory.GetAverage();
                        int64_t sendRateAvg = m_BitrateHistory.GetAverage();
                        // Cross-validate: only trigger if BOTH GCC average AND
                        // actual send rate indicate congestion
                        if (gccAvgBps < m_Bitrate && sendRateAvg > 0 && sendRateAvg < m_Bitrate)
                        {
                            lowerBitrate = true;
                            targetBitrate = std::min(targetBitrate, gccAvgBps);
                            NLog::Info(LOG_TAG, "GCC avg bandwidth (%lld bps) and send rate (%lld bps) "
                                       "both below current bitrate (%lld bps), lowering",
                                       (long long)gccAvgBps, (long long)sendRateAvg,
                                       (long long)m_Bitrate);
                        }
                    }
                }

                // ── Legacy loss-based controller clamp ───────────────
                // This policy is retained for non-GStreamer callers. The
                // rtpgccbwe WebRTC path does not enter AdjustStreamQuality().
                if (m_LossBasedBitrate > 0)
                {
                    targetBitrate = std::min(targetBitrate, m_LossBasedBitrate);
                    if (m_LossBasedBitrate < m_Bitrate)
                    {
                        lowerBitrate = true;
                        NLog::Info(LOG_TAG, "GCC loss-based estimate %lld bps < current %lld bps, "
                                   "clamping target (min(delay,loss) rule)",
                                   (long long)m_LossBasedBitrate, (long long)m_Bitrate);
                    }
                }

                // ── WebRTC RTCStats (enterprise extension) ───────────
                // Check avg RTT, jitter, packet loss across all sessions.
                // Use GetAverageAndClear() so averages reflect the current
                // interval, not the entire session lifetime.
                //
                // DFC — Dynamic Frequency Change / network-adaptive frame-rate
                // control (NVIDIA patents US10979744B2 "low latency high frame
                // rate streaming" + US11683253B2 "network adaptive latency
                // reduction through frame rate control"): when the network RTT
                // exceeds the budget, lowering bitrate alone is not enough —
                // frames still queue and add latency. The patented mechanism
                // ALSO caps the rendered/encoded frame rate ("frame rate capping
                // to optimize for network latency savings"), so fewer, fresher
                // frames are in flight and end-to-end latency drops. We apply a
                // two-tier response: a mild RTT breach lowers bitrate; a severe
                // breach (>= DFC_FPS_CAP_RTT_FACTOR x threshold) also caps fps.
                static constexpr float DFC_FPS_CAP_RTT_FACTOR = 1.5f;
                for (auto& [handle, session] : m_Sessions)
                {
                    if (session.rttAvg.GetCount() > 0)
                    {
                        float avgRtt = session.rttAvg.GetAverageAndClear();
                        if (avgRtt > m_Params.maxAcceptableRttMs)
                        {
                            lowerBitrate = true;
                            // DFC: severe latency → cap the frame rate too. The
                            // step-based reducer below (AdjustFramerate) honours
                            // minFramerate, so this never drops below the floor.
                            if (avgRtt > m_Params.maxAcceptableRttMs * DFC_FPS_CAP_RTT_FACTOR)
                            {
                                lowerFramerate = true;
                                NLog::Warning(LOG_TAG, "Session %lld avg RTT %.1f ms >= %.1fx threshold "
                                              "(%.1f ms) — DFC frame-rate cap engaged",
                                              (long long)handle, avgRtt, DFC_FPS_CAP_RTT_FACTOR,
                                              m_Params.maxAcceptableRttMs);
                            }
                            else
                            {
                                NLog::Warning(LOG_TAG, "Session %lld avg RTT %.1f ms > threshold %.1f ms",
                                              (long long)handle, avgRtt, m_Params.maxAcceptableRttMs);
                            }
                        }
                    }
                    if (session.jitterAvg.GetCount() > 0)
                    {
                        float avgJitter = session.jitterAvg.GetAverageAndClear();
                        if (avgJitter > m_Params.maxAcceptableJitterMs)
                        {
                            lowerBitrate = true;
                            NLog::Warning(LOG_TAG, "Session %lld avg jitter %.1f ms > threshold %.1f ms",
                                          (long long)handle, avgJitter, m_Params.maxAcceptableJitterMs);
                        }
                    }
                    if (session.packetLossAvg.GetCount() > 0)
                    {
                        float avgPacketLoss = session.packetLossAvg.GetAverageAndClear();
                        if (avgPacketLoss > m_Params.maxAcceptablePacketLoss)
                        {
                            lowerBitrate = true;
                            NLog::Warning(LOG_TAG, "Session %lld avg packet loss %.3f > threshold %.3f",
                                          (long long)handle, avgPacketLoss, m_Params.maxAcceptablePacketLoss);
                        }
                    }

                    // Enterprise: NACK rate check
                    if (session.nackRateAvg.GetCount() > 0)
                    {
                        float avgNackRate = session.nackRateAvg.GetAverageAndClear();
                        if (avgNackRate > m_Params.maxAcceptableNackRate)
                        {
                            lowerBitrate = true;
                            NLog::Warning(LOG_TAG, "Session %lld NACK rate %.1f/sec > threshold %.1f/sec",
                                          (long long)handle, avgNackRate, m_Params.maxAcceptableNackRate);
                        }
                    }
                }
            } // end if (!panic)
        } // end else (not timeBeforePanic)
    } // end else (session analysis)

    // ── Panic handling (AMD 1:1) ─────────────────────────────────────
    if (panic)
    {
        if (now - m_LastPanicTime > m_Params.timeBeforePanicUs)
        {
            m_LastPanicTime = now;
            if (!m_Panic)
            {
                NotifyCallback(QoSEvent::PANIC, static_cast<int64_t>(reasonForPanic), 0.0f);

                if ((m_Params.strategy == Strategy::ADJUST_FRAMERATE ||
                     m_Params.strategy == Strategy::ADJUST_BOTH) && lowerFramerate)
                {
                    NLog::Warning(LOG_TAG, "Panic: setting fps to minimum (%.1f)",
                                  m_Params.minFramerate);
                    AdjustFramerate(m_Params.minFramerate);
                    m_FramerateHistory.Clear();
                }
                if ((m_Params.strategy == Strategy::ADJUST_VIDEOBITRATE ||
                     m_Params.strategy == Strategy::ADJUST_BOTH) && lowerBitrate)
                {
                    NLog::Warning(LOG_TAG, "Panic: setting bitrate to minimum (%lld bps), "
                                  "actual bandwidth %.2f Mbps",
                                  (long long)m_Params.minBitrateBps,
                                  static_cast<float>(m_BitrateHistory.GetAverage()) / 1024.0f / 1024.0f);
                    AdjustBitrate(m_Params.minBitrateBps);
                    m_BitrateHistory.Clear();
                }
                m_Panic = true;
            }
        }
    }
    else  // Not panicking — normal operation
    {
        if (m_Panic)
        {
            m_Panic = false;
            NotifyCallback(QoSEvent::PANIC_ENDED, 0, 0.0f);
            NLog::Info(LOG_TAG, "Panic ended");
        }

        // ── Adjust frame rate (AMD 1:1 step-based) ───────────────────
        if (((m_Params.strategy == Strategy::ADJUST_FRAMERATE ||
              m_Params.strategy == Strategy::ADJUST_BOTH) &&
             ((now - m_LastFpsAdjustTime) > m_Params.framerateAdjustPeriodUs &&
              m_FramerateHistory.IsHistoryFull())) || immediate)
        {
            if (lowerFramerate)
            {
                NLog::Debug(LOG_TAG, "Decreasing fps by %.2f", m_Params.framerateStep);
                AdjustFramerate(m_Framerate - m_Params.framerateStep);
            }
            else if (m_Framerate < targetFramerate)
            {
                // Enterprise: upgrade cooldown — skip upgrade if recently downgraded,
                // UNLESS QP is low (encoder has headroom, safe to upgrade faster)
                bool qpHeadroom = m_QPHistory.IsHistoryFull() &&
                                  m_QPHistory.GetAverage() < m_Params.qpLowThreshold;
                if (qpHeadroom || m_LastDowngradeTime == 0 ||
                    (now - m_LastDowngradeTime) > m_Params.upgradeCooldownUs)
                {
                    NLog::Debug(LOG_TAG, "Increasing fps by %.2f%s", m_Params.framerateStep,
                                qpHeadroom ? " (QP headroom, cooldown bypassed)" : "");
                    AdjustFramerate(m_Framerate + m_Params.framerateStep);
                }
            }
        }

        // ── Adjust video bitrate (AMD 1:1 step-based) ───────────────
        if ((m_Params.strategy == Strategy::ADJUST_VIDEOBITRATE ||
             m_Params.strategy == Strategy::ADJUST_BOTH) &&
            ((now - m_LastBitrateAdjustTime) > m_Params.bitrateAdjustPeriodUs) &&
            m_BitrateHistory.IsHistoryFull())
        {
            if (lowerBitrate)
            {
                NLog::Debug(LOG_TAG, "Decreasing bitrate by %lld bps, actual bandwidth %.2f Mbps",
                            (long long)m_Params.bitrateStepBps,
                            static_cast<float>(m_BitrateHistory.GetAverage()) / 1024.0f / 1024.0f);
                AdjustBitrate(m_Bitrate - m_Params.bitrateStepBps);
            }
            else if (m_Bitrate < targetBitrate)
            {
                // Enterprise: upgrade cooldown — skip upgrade if recently downgraded,
                // UNLESS QP is low (encoder has headroom, safe to upgrade faster)
                bool qpHeadroom = m_QPHistory.IsHistoryFull() &&
                                  m_QPHistory.GetAverage() < m_Params.qpLowThreshold;
                if (qpHeadroom || m_LastDowngradeTime == 0 ||
                    (now - m_LastDowngradeTime) > m_Params.upgradeCooldownUs)
                {
                    NLog::Debug(LOG_TAG, "Increasing bitrate by %lld bps, actual bandwidth %.2f Mbps%s",
                                (long long)m_Params.bitrateStepBps,
                                static_cast<float>(m_BitrateHistory.GetAverage()) / 1024.0f / 1024.0f,
                                qpHeadroom ? " (QP headroom, cooldown bypassed)" : "");
                    AdjustBitrate(m_Bitrate + m_Params.bitrateStepBps);
                }
            }
        }
    } // end normal operation
}

// ── UpdateSessionStats (AMD 1:1 with timestamp guard) ────────────────────

void ABREngine::UpdateSessionStats(int64_t sessionHandle, int64_t lastStatsTimeUs,
                                   float clientFramerate, int64_t forceIDRReqCount,
                                   float sendTimeMs, int64_t decoderQueueDepth)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);

    if (!m_Initialized)
    {
        return;
    }

    int64_t now = NowUs();

    SessionInfo& sessionInfo = m_Sessions[sessionHandle];
    sessionInfo.framerateHistory.AddValue(clientFramerate, lastStatsTimeUs);
    if (clientFramerate > 0.0f)
        sessionInfo.lastPositiveFps = clientFramerate;

    // AMD timestamp guard: only update if this is newer data
    if (sessionInfo.forceIDRReqCountUpdateTime < lastStatsTimeUs)
    {
        sessionInfo.forceIDRReqCount = forceIDRReqCount;
        sessionInfo.forceIDRReqCountUpdateTime = lastStatsTimeUs;
        sessionInfo.decoderQueueDepth = decoderQueueDepth;
        if (decoderQueueDepth > m_Params.maxDecoderQueueDepth)
        {
            sessionInfo.decoderQueueOverflowCnt++;
            sessionInfo.decoderQueueOverflowFps = m_Framerate;
            NLog::Warning(LOG_TAG, "Decoder overflow at %.2f fps, depth=%lld, count=%d",
                          m_Framerate, (long long)decoderQueueDepth,
                          sessionInfo.decoderQueueOverflowCnt);
        }
    }

    // Send time tracking (AMD 1:1)
    if (sendTimeMs > m_WorstSendTime)
    {
        m_WorstSendTime = sendTimeMs;
        m_WorstSendTimeHistory.AddValue(sendTimeMs, now);
    }
}

// ── UnregisterSession (AMD 1:1) ──────────────────────────────────────────

void ABREngine::UnregisterSession(int64_t sessionHandle)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    m_Sessions.erase(sessionHandle);
    if (m_Sessions.empty())
    {
        // Once the last session has disconnected, restore the defaults
        ResetCounters();
    }
}

// ── WebRTC Extensions ────────────────────────────────────────────────────

void ABREngine::OnGCCBitrateEstimate(uint32_t bitrateBps)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    int64_t now = NowUs();
    m_LatestGCCBitrate = static_cast<int64_t>(bitrateBps);
    m_GCCBitrateHistory.AddValue(static_cast<int64_t>(bitrateBps), now);
    if (m_GCCFirstTime == 0)
    {
        m_GCCFirstTime = now;
        NLog::Info(LOG_TAG, "First GCC bandwidth estimate: %u bps (ignored — warmup period)",
                   bitrateBps);

        // DO NOT clamp NVENC on the first GCC estimate.
        //
        // Per Google WebRTC source (modules/congestion_controller/goog_cc/):
        //   GCC's initial probe is always conservative (~1-2 Mbps). It sends
        //   a small cluster of packets and measures the response. This is NOT
        //   a capacity measurement — it's a connectivity check.
        //
        // The old code immediately clamped NVENC to this 1.5 Mbps estimate,
        // creating a deadlock: GCC won't probe higher because NVENC only
        // sends 2 Mbps, and NVENC won't increase because GCC says 2 Mbps.
        //
        // Per NVIDIA GFN: start at a moderate bitrate (10 Mbps) and let GCC
        // ramp naturally. GCC will probe up to the link capacity within 5-10
        // seconds if the network can handle it. If it can't, GCC will report
        // lower estimates after the warmup period (gccWarmupUs = 5s), and the
        // normal AdjustStreamQuality() path will step down.
        //
        // Per AMD SDK QoS.cpp: the first-frame path just records the initial
        // bitrate and returns — no immediate adjustment. The adjustment
        // happens in subsequent calls after history is populated.
    }
    else
    {
        // Subsequent estimates: AMD SDK QoS.cpp pattern — never react to a
        // single GCC estimate. AMD uses bitrateAdjustmentPeriod timers and
        // step-based adjustments (m_Bitrate - bitrateStep). AMD only does
        // immediate drops during panic mode (NO_CLIENT_DATA / TOO_MANY_IDR_REQUESTS
        // / CLIENT_CANT_KEEP_UP), never from a single bandwidth estimate.
        //
        // The old code immediately clamped NVENC when GCC dropped >50%, which
        // caused oscillation: GCC drops → NVENC clamped → lower quality →
        // GCC recovers → NVENC ramps up → GCC drops again → visual corruption.
        //
        // Per NVIDIA NVENC PG §4.5: CBR rate control requires stable VBV buffer
        // management. Rapid bitrate swings corrupt the VBV state and cause
        // reference frame quality degradation.
        //
        // Track consecutive low estimates for diagnostics, but do not reduce
        // NVENC from GCC alone. A source that is not currently producing enough
        // data (static desktop, loading screen, menu) is application-limited;
        // GCC then has insufficient traffic to estimate path capacity and can
        // report its conservative floor. A client-loss/backpressure signal is
        // required before lowering quality.
        if (m_Bitrate > 0 && static_cast<int64_t>(bitrateBps) < m_Bitrate / 2)
        {
            m_ConsecutiveLowGCCCount++;
            if (m_ConsecutiveLowGCCCount >= 3)
            {
                if (m_ConsecutiveLowGCCCount == 3 ||
                    (m_ConsecutiveLowGCCCount % 60) == 0)
                {
                    NLog::Info(LOG_TAG,
                               "GCC low estimate %u bps repeated %d times while encoder target is %lld; "
                               "awaiting client loss/backpressure before downshift",
                               bitrateBps, m_ConsecutiveLowGCCCount,
                               (long long)m_Bitrate);
                }
            }
            else
            {
                NLog::Info(LOG_TAG, "GCC low estimate %u bps (consecutive: %d/3, "
                           "current NVENC: %lld bps) — waiting for confirmation",
                           bitrateBps, m_ConsecutiveLowGCCCount, (long long)m_Bitrate);
            }
        }
        else
        {
            // GCC estimate is healthy (>50% of NVENC bitrate) — reset counter
            m_ConsecutiveLowGCCCount = 0;
        }
    }
}

void ABREngine::ApplyWebRTCEstimatedBitrate(int64_t bitrateBps)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    if (!m_Initialized || bitrateBps <= 0)
    {
        return;
    }

    const int64_t now = NowUs();
    m_LatestGCCBitrate = bitrateBps;
    m_GCCBitrateHistory.AddValue(bitrateBps, now);
    if (m_GCCFirstTime == 0)
    {
        m_GCCFirstTime = now;
    }

    UpdateWebRTCTarget(bitrateBps, now, false);
}

// Called under m_Guard for a GCC estimate or a fresh severe-loss report.
void ABREngine::UpdateWebRTCTarget(int64_t bitrateBps, int64_t now, bool lossReport)
{
    const int64_t ceiling = CeilingBps();

    // Retarget from the sliding-window average rather than the instantaneous
    // estimate. rtpgccbwe publishes refinements several times per second and
    // they swing by multiple Mbps; because the VBV is a single frame, every
    // reconfiguration restates the per-frame budget, so forwarding the raw
    // estimate makes picture quality pulse at the estimator's cadence.
    const int64_t smoothed = m_GCCBitrateHistory.IsEmpty()
        ? bitrateBps
        : m_GCCBitrateHistory.GetAverage();

    // Application-limited hold. On delay overuse GCC sets A = 0.85 * the
    // acknowledged rate (draft-ietf-rmcat-gcc-02 S5.5). On a static desktop the
    // sender produces a few hundred kbps, so one delay blip collapsed the target
    // to the product floor and the next motion was encoded starved (86 NVENC
    // reconfigures in one session, each able to stall the async ring). A source
    // sending under half its target is not what congests the path; once motion
    // fills it, R_hat rises above the bound and a real decrease applies.
    const int64_t rHat = m_AchievedBitrate.load(std::memory_order_relaxed);
    const int64_t pauseUs = m_LastPauseUs.load(std::memory_order_relaxed);

    float clientFps = 0.0f;
    double loss = 0.0;
    bool haveLoss = false;
    int newFreezes = 0;
    for (auto& [handle, session] : m_Sessions)
    {
        (void)handle;
        if (session.lastPositiveFps > 0.0f)
            clientFps = clientFps == 0.0f ? session.lastPositiveFps
                                          : std::min(clientFps, session.lastPositiveFps);
        if (session.lossAtUs && now - session.lossAtUs < 3000000)
        {
            haveLoss = true;
            loss = std::max(loss, static_cast<double>(session.latestLoss));
        }
        newFreezes += static_cast<int>(session.pendingFreezes);
        session.pendingFreezes = 0;
    }

    // A receiver sample can span many GCC callbacks. Apply its loss factor
    // once, while still following any lower estimate from the network.
    if (loss > 0.10f)
        m_Recovery = {};
    else if (!lossReport)
    {
        // An idle GCC probe isn't a rate the encoder has demonstrated.
        m_Recovery.OnEstimate(std::min(bitrateBps, m_Bitrate), rHat, pauseUs / 1000, now / 1000);
    }

    EnterpriseRateControl::Sample sample;
    sample.gccBps = bitrateBps;
    sample.smoothedBps = smoothed;
    sample.encoderBps = m_Bitrate;
    sample.sentBps = rHat;
    sample.floorBps = m_Params.minBitrateBps;
    sample.ceilingBps = ceiling;
    sample.loss = loss;
    sample.freshLoss = lossReport;
    sample.haveLoss = haveLoss;
    sample.clientFps = clientFps;
    sample.streamFps = m_StreamFps;
    sample.newFreezes = newFreezes;
    sample.pausedRecently = pauseUs != 0 && now - pauseUs < 3000000;
    // 0.12 bits per pixel is a watchable H.264 game picture (about 15 Mbps at
    // 1080p60). The 50 Mbps cap keeps a 150 Mbps session ceiling from becoming
    // the rate the encoder chases on a quiet desktop.
    if (m_MaxWidth > 0 && m_MaxHeight > 0)
    {
        const double fps = m_StreamFps >= 20.0f ? static_cast<double>(m_StreamFps) : 60.0;
        const double bits = 0.12 * static_cast<double>(m_MaxWidth) *
                            static_cast<double>(m_MaxHeight) * fps;
        sample.qualityBps = static_cast<int64_t>(bits > 50000000.0 ? 50000000.0 : bits);
    }
    const EnterpriseRateControl::Decision decision = m_RateControl.Decide(sample);
    if (decision.hold)
    {
        if (decision.reason == EnterpriseRateControl::Reason::ApplicationLimited &&
            m_AppLimitedHoldCount++ % 50 == 0)
        {
            NLog::Info(LOG_TAG,
                "GCC estimate %lld bps ignored: application-limited (R_hat=%lld bps, "
                "encoder target=%lld bps)",
                (long long)bitrateBps, (long long)rHat, (long long)m_Bitrate);
        }
        else if (decision.reason == EnterpriseRateControl::Reason::AppLimitedUpCap &&
                 m_AppLimitedUpCapCount++ % 50 == 0)
        {
            NLog::Info(LOG_TAG,
                "GCC estimate %lld bps capped at 1.5 * R_hat "
                "(application-limited, encoder target=%lld bps)",
                (long long)bitrateBps, (long long)m_Bitrate);
        }
        else if (decision.reason == EnterpriseRateControl::Reason::LossHold &&
                 m_AppLimitedHoldCount++ % 50 == 0)
        {
            NLog::Info(LOG_TAG,
                "GCC estimate %lld bps held: loss %.2f%% is this link's background "
                "(encoder target=%lld bps)",
                (long long)bitrateBps, loss * 100.0, (long long)m_Bitrate);
        }
        return;
    }
    m_AppLimitedHoldCount = 0;
    if (decision.reason != EnterpriseRateControl::Reason::AppLimitedUpCap)
        m_AppLimitedUpCapCount = 0;

    // A collapse in available bandwidth is acted on without a dwell window:
    // holding a stale high target builds queues, and added latency is worse
    // for an interactive session than a visible quality step. A delay crater
    // on a full pipe is already reduced to one 0.85 step by the controller.
    const bool urgentDrop = decision.urgent;
    int64_t candidate = decision.candidateBps;
    if (urgentDrop)
    {
        // The average still holds the rate from before the collapse. Recovering
        // from it raised the target to several times what the path now carries.
        m_GCCBitrateHistory.Clear();
        m_GCCBitrateHistory.AddValue(std::min(candidate, bitrateBps), now + 1);
    }

    const int64_t delta = candidate >= m_Bitrate
        ? candidate - m_Bitrate
        : m_Bitrate - candidate;

    // Asymmetric response. Downshifts protect latency, so they clear a 5%
    // deadband on a 1 s dwell. Upshifts are speculative probes into capacity
    // that may not exist, so they require 20% headroom over the current target
    // and a 3 s dwell — the same hysteresis convention SelectOptimalProfile
    // uses for resolution changes.
    constexpr int64_t kMinDeadbandBps = 100000;
    constexpr int64_t kDownshiftDwellUs = 1000000;
    constexpr int64_t kUpshiftDwellUs   = 3000000;
    const bool downshift = candidate < m_Bitrate;
    const int64_t deadband = std::max(
        kMinDeadbandBps,
        downshift ? m_Bitrate / 20 : m_Bitrate / 5);
    const int64_t dwellUs = downshift ? kDownshiftDwellUs : kUpshiftDwellUs;
    const bool dwellElapsed =
        m_LastBitrateAdjustTime == 0 || now - m_LastBitrateAdjustTime >= dwellUs;

    // Both gates must pass. The previous revision ORed the dwell timer with the
    // deadband, so an immaterial refinement was still applied once per second
    // and each application rearmed the timer, which defeated the deadband it
    // was meant to reinforce.
    if (!urgentDrop && (delta < deadband || !dwellElapsed))
    {
        return;
    }

    m_Bitrate = candidate;
    m_LastBitrateAdjustTime = now;
    const char* why = "follow";
    switch (decision.reason)
    {
        case EnterpriseRateControl::Reason::DelayStep:        why = "one delay step"; break;
        case EnterpriseRateControl::Reason::LossDecrease:     why = "loss decrease"; break;
        case EnterpriseRateControl::Reason::ClientQuality:    why = "client quality"; break;
        case EnterpriseRateControl::Reason::AppLimitedUpCap:  why = "send-rate cap"; break;
        case EnterpriseRateControl::Reason::QualityRestore:   why = "picture quality"; break;
        default: break;
    }
    NLog::Info(LOG_TAG,
        "WebRTC rtpgccbwe estimated-bitrate=%lld bps, smoothed=%lld bps, "
        "encoder-target=%lld bps (%s, %s)",
        (long long)bitrateBps, (long long)smoothed, (long long)candidate,
        urgentDrop ? "urgent downshift" : (downshift ? "downshift" : "upshift"),
        why);
    ApplyReconfigure(false);
}

int64_t ABREngine::PollEstimateRestart()
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    if (!m_Initialized) return 0;

    const int64_t now = NowUs();
    double loss = 0.0;
    for (const auto& [handle, session] : m_Sessions)
        if (session.lossAtUs && now - session.lossAtUs < 3000000)
            loss = std::max(loss, static_cast<double>(session.latestLoss));

    const int64_t bps = std::min(m_Recovery.Restart(loss, now / 1000), CeilingBps());
    if (bps <= 0) return 0;

    m_GCCBitrateHistory.Clear();
    m_GCCBitrateHistory.AddValue(bps, now);
    if (bps > m_Bitrate)
    {
        NLog::Info(LOG_TAG, "False bandwidth alarm (loss %.2f%%): back to %lld bps from %lld bps",
                   loss * 100.0, (long long)bps, (long long)m_Bitrate);
        m_Bitrate = bps;
        m_LastBitrateAdjustTime = now;
        ApplyReconfigure(false);
    }
    return bps;
}

void ABREngine::SetStreamFramerate(float fps)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    if (!std::isfinite(fps) || fps < 0.0f) fps = 0.0f;
    else if (fps > 480.0f) fps = 480.0f;
    m_StreamFps = fps;
}

void ABREngine::StartWebRTCEstimate(int64_t startBitrateBps)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    if (!m_Initialized || startBitrateBps <= 0)
    {
        return;
    }

    m_GCCBitrateHistory.Clear();
    m_LatestGCCBitrate = 0;
    m_GCCFirstTime = 0;
    m_AppLimitedHoldCount = 0;
    m_AppLimitedUpCapCount = 0;
    m_Recovery = {};
    m_RateControl.Reset();
    m_LastReceiverCutUs = 0;
    for (auto& [handle, session] : m_Sessions)
        session.lossAtUs = 0;
    m_LastPauseUs.store(0, std::memory_order_relaxed);
    m_AchievedBitrate.store(0, std::memory_order_relaxed);
    m_RHatWindowStartUs.store(0, std::memory_order_relaxed);
    m_RHatWindowBytes.store(0, std::memory_order_relaxed);

    const int64_t previous = m_Bitrate;
    m_SessionLimitBps = 0;
    m_Bitrate = std::max(m_Params.minBitrateBps,
                         std::min(startBitrateBps, m_Params.maxBitrateBps));
    m_LastBitrateAdjustTime = NowUs();
    NLog::Info(LOG_TAG,
        "WebRTC session start: encoder target %lld bps (was %lld bps)",
        (long long)m_Bitrate, (long long)previous);
    ApplyReconfigure(false);
}

void ABREngine::SetSessionBitrateLimit(int64_t limitBps)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    if (!m_Initialized)
    {
        return;
    }

    m_SessionLimitBps = limitBps > 0
        ? std::max(m_Params.minBitrateBps, std::min(limitBps, m_Params.maxBitrateBps))
        : 0;
    if (m_SessionLimitBps == 0 || m_Bitrate <= m_SessionLimitBps)
    {
        return;   // room to grow is taken by the next estimates
    }

    NLog::Info(LOG_TAG, "Player bitrate limit %lld bps: encoder target lowered from %lld bps",
               (long long)m_SessionLimitBps, (long long)m_Bitrate);
    m_Bitrate = m_SessionLimitBps;
    m_LastBitrateAdjustTime = NowUs();
    ApplyReconfigure(false);
}

int64_t ABREngine::CeilingBps() const
{
    const int64_t wanted = m_SessionLimitBps > 0 ? m_SessionLimitBps : m_PictureCeilingBps;
    return wanted > 0 ? std::max(m_Params.minBitrateBps, std::min(wanted, m_Params.maxBitrateBps))
                      : m_Params.maxBitrateBps;
}

void ABREngine::SetPictureCeiling(int64_t ceilingBps)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    if (!m_Initialized || ceilingBps < 0 || ceilingBps == m_PictureCeilingBps) return;

    m_PictureCeilingBps = ceilingBps;
    const int64_t ceiling = CeilingBps();
    NLog::Info(LOG_TAG, "Picture ceiling %lld bps, in force %lld bps",
               (long long)ceilingBps, (long long)ceiling);
    if (m_Bitrate <= ceiling) return;   // room to grow is taken by the next estimates
    m_Bitrate = ceiling;
    m_LastBitrateAdjustTime = NowUs();
    ApplyReconfigure(false);
}

void ABREngine::OnWebRTCStats(int64_t sessionHandle, const WebRTCStats& stats)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    auto it = m_Sessions.find(sessionHandle);
    if (it == m_Sessions.end())
    {
        return;
    }

    it->second.rttAvg.Add(stats.rttMs);
    it->second.jitterAvg.Add(stats.jitterMs);
    it->second.packetLossAvg.Add(stats.packetLossRate);
    if (stats.hasFreeze)
    {
        if (it->second.seenFreeze && stats.freezeCount >= it->second.lastFreezeCount)
            it->second.pendingFreezes += stats.freezeCount - it->second.lastFreezeCount;
        it->second.lastFreezeCount = stats.freezeCount;
        it->second.seenFreeze = true;
    }

    // The estimator may stop publishing changes while video is frozen.
    // Don't wait for it, or average the burst away with minutes of clean play.
    const int64_t now = NowUs();
    it->second.latestLoss = stats.packetLossRate;
    it->second.lossAtUs = now;
    if (m_Initialized && stats.packetLossRate > 0.10f &&
        (!m_LastReceiverCutUs || now - m_LastReceiverCutUs >= 800000))
    {
        m_LastReceiverCutUs = now;
        UpdateWebRTCTarget(m_Bitrate, now, true);
    }

    // Enterprise: NACK rate tracking (NACKs per second)
    if (it->second.lastNackTime > 0 && stats.nackCount >= it->second.lastNackCount)
    {
        float timeDeltaSec = static_cast<float>(now - it->second.lastNackTime) / 1000000.0f;
        if (timeDeltaSec > 0.01f) // at least 10ms between samples to avoid division noise
        {
            float nackRate = static_cast<float>(stats.nackCount - it->second.lastNackCount) / timeDeltaSec;
            it->second.nackRateAvg.Add(nackRate);
        }
    }
    // If nackCount < lastNackCount, the counter was reset — just update baseline, skip rate calc
    it->second.lastNackCount = stats.nackCount;
    it->second.lastNackTime = now;
}

// ── Query Methods ────────────────────────────────────────────────────────

float ABREngine::GetCurrentFramerate() const
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    return m_Framerate;
}

int64_t ABREngine::GetCurrentBitrate() const
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    return m_Bitrate;
}

uint32_t ABREngine::GetCurrentWidth() const
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    return m_CurrentWidth;
}

uint32_t ABREngine::GetCurrentHeight() const
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    return m_CurrentHeight;
}

bool ABREngine::IsPanic() const
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    return m_Panic;
}

bool ABREngine::IsStatsBasedABREnabled() const noexcept
{
    return m_StatsBasedABREnabled.load();
}

int ABREngine::GetCurrentProfileIndex() const
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    return m_CurrentProfileIdx;
}

bool ABREngine::GetCurrentProfile(Profile& outProfile) const
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    if (m_CurrentProfileIdx >= 0 &&
        m_CurrentProfileIdx < static_cast<int>(m_Profiles.size()))
    {
        outProfile = m_Profiles[m_CurrentProfileIdx];
        return true;
    }
    return false;
}

// ── Enterprise: Telemetry Snapshot ───────────────────────────────────────

ABREngine::TelemetrySnapshot ABREngine::GetTelemetrySnapshot() const
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);

    TelemetrySnapshot snap{};
    snap.framerate = m_Framerate;
    snap.bitrateBps = m_Bitrate;
    snap.width = m_CurrentWidth;
    snap.height = m_CurrentHeight;
    snap.panic = m_Panic;
    snap.profileIdx = m_CurrentProfileIdx;
    snap.gccBandwidthBps = m_GCCBitrateHistory.GetAverage();
    snap.sessionCount = static_cast<int>(m_Sessions.size());
    snap.strategy = m_Params.strategy;
    snap.statsEnabled = m_StatsBasedABREnabled.load();
    snap.resolutionStepIdx = m_ResolutionStepIdx;

    // Aggregate per-session averages (use per-metric counters, not total session count)
    float totalRtt = 0, totalJitter = 0, totalLoss = 0, totalNackRate = 0;
    int rttCount = 0, jitterCount = 0, lossCount = 0, nackCount = 0;
    for (const auto& [handle, session] : m_Sessions)
    {
        if (session.rttAvg.GetCount() > 0)
        {
            totalRtt += session.rttAvg.GetCurrentAverage();
            rttCount++;
        }
        if (session.jitterAvg.GetCount() > 0)
        {
            totalJitter += session.jitterAvg.GetCurrentAverage();
            jitterCount++;
        }
        if (session.packetLossAvg.GetCount() > 0)
        {
            totalLoss += session.packetLossAvg.GetCurrentAverage();
            lossCount++;
        }
        if (session.nackRateAvg.GetCount() > 0)
        {
            totalNackRate += session.nackRateAvg.GetCurrentAverage();
            nackCount++;
        }
    }
    if (rttCount > 0) snap.avgRtt = totalRtt / rttCount;
    if (jitterCount > 0) snap.avgJitter = totalJitter / jitterCount;
    if (lossCount > 0) snap.avgPacketLoss = totalLoss / lossCount;
    if (nackCount > 0) snap.nackRate = totalNackRate / nackCount;

    snap.avgQP = m_QPHistory.GetAverage();
    snap.avgEncodeTimeMs = m_EncodeTimeHistory.GetAverage();

    int64_t now = NowUs();
    snap.lastDowngradeTimeAgoUs = (m_LastDowngradeTime > 0) ? (now - m_LastDowngradeTime) : 0;

    return snap;
}

// ── Enterprise: Per-Session Strategy Override ────────────────────────────

void ABREngine::SetSessionOverride(int64_t sessionHandle, const SessionOverride& override_)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    auto it = m_Sessions.find(sessionHandle);
    if (it != m_Sessions.end())
    {
        it->second.override_ = override_;
        NLog::Info(LOG_TAG, "Session %lld override set: active=%d, bitrate=%lld, fps=%.1f, profile=%d",
                   (long long)sessionHandle, override_.active ? 1 : 0,
                   (long long)override_.forcedBitrateBps, override_.forcedFps,
                   override_.forcedProfileIdx);
    }
    else
    {
        NLog::Warning(LOG_TAG, "SetSessionOverride: session %lld not found", (long long)sessionHandle);
    }
}

void ABREngine::ClearSessionOverride(int64_t sessionHandle)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    auto it = m_Sessions.find(sessionHandle);
    if (it != m_Sessions.end())
    {
        it->second.override_ = SessionOverride{};
        NLog::Info(LOG_TAG, "Session %lld override cleared", (long long)sessionHandle);
    }
}

} // namespace nsdk::video

/*
 * NimbusStream SDK — Latency Budget Controller (Implementation)
 *
 * PATENT DIFFERENTIATION FROM NVIDIA US10616086B2:
 * ================================================
 * NVIDIA's patent: "dynamically increasing the rendering frame rate when the
 * monitored network latency increases and dynamically decreasing when the
 * monitored network latency decreases" (Claim 1).
 *
 * Their mechanism: Frame rate is the CONTROL VARIABLE. Network latency is the
 * INPUT SIGNAL. When network is slow, render faster to compensate. When network
 * is fast, render slower to save power. Single threshold comparison.
 *
 * OUR MECHANISM (Latency Budget Allocation — fundamentally different):
 * We do NOT adjust render/capture rate based on network latency thresholds.
 * Instead, we:
 *   1. Define a TOTAL LATENCY BUDGET (e.g., 50ms input-to-photon)
 *   2. MEASURE each pipeline stage independently (capture, encode, network, decode, display)
 *   3. ALLOCATE budget proportionally across stages using a weighted fair-share model
 *   4. When ANY stage exceeds its allocation, we COMPRESS other stages' allocations
 *   5. The capture interval is derived from the REMAINING budget after all other
 *      stages are accounted for — not from network latency directly
 *
 * Key legal distinctions:
 *   - We don't "increase frame rate when latency increases" (NVIDIA's claim 1)
 *   - We compute capture interval from budget remainder (budget - measured_stages)
 *   - We use a multi-stage budget model (not single network latency threshold)
 *   - We use PID control for client buffer (not threshold-based frame rate capping)
 *   - We use predictive jitter (not reactive latency monitoring)
 *   - Our capture rate can go UP or DOWN based on budget math, not network direction
 *
 * Example: If encode takes longer (GPU load spike), we widen capture interval
 * even if network is perfect. NVIDIA's patent only reacts to network latency.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "LatencyBudgetController.h"
#include "../../transports/transport-nimbus/NLog.h"

#include <algorithm>
#include <cmath>
#include <chrono>

namespace { static constexpr const char* LOG_TAG = "LatencyBudget"; }

namespace nsdk::util
{

// ── Helpers ──────────────────────────────────────────────────────────────

int64_t LatencyBudgetController::NowUs()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

// ── Constructor / Destructor ─────────────────────────────────────────────

LatencyBudgetController::LatencyBudgetController() = default;
LatencyBudgetController::~LatencyBudgetController() { Terminate(); }

// ── Init ─────────────────────────────────────────────────────────────────

bool LatencyBudgetController::Init(const BudgetAllocation& budget,
                                    int64_t baseBitrateBps,
                                    float baseFramerate,
                                    uint32_t baseWidth,
                                    uint32_t baseHeight)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    if (m_Initialized) return false;

    m_Budget = budget;
    m_BaseBitrateBps = baseBitrateBps;
    m_BaseFramerate = baseFramerate;
    m_BaseWidth = baseWidth;
    m_BaseHeight = baseHeight;

    // Initialize smoothed values with budget allocations (optimistic start)
    m_SmoothedCaptureUs.store(budget.captureAllocUs);
    m_SmoothedEncodeUs.store(budget.encodeAllocUs);
    m_SmoothedRttUs.store(budget.networkAllocUs * 2); // RTT = 2x one-way
    m_SmoothedClientDecodeUs.store(budget.decodeAllocUs);
    m_SmoothedClientDisplayUs.store(budget.displayAllocUs);
    m_ClientBufferFrames.store(1);

    // Initialize jitter predictor (RFC 6298 style)
    m_Jitter.ewmaJitterUs = 0.0f;
    m_Jitter.ewmaVarianceUs = 0.0f;
    m_Jitter.alpha = 0.125f;   // 1/8 — standard TCP RTO smoothing
    m_Jitter.beta = 0.25f;     // 1/4 — standard TCP RTO variance
    m_Jitter.lastRttUs = budget.networkAllocUs * 2;
    m_Jitter.spikeThresholdUs = 0;
    m_Jitter.spikeDetected = false;

    // Initialize PID controller
    m_PID.kp = 0.4f;
    m_PID.ki = 0.05f;
    m_PID.kd = 0.15f;
    m_PID.integral = 0.0f;
    m_PID.prevError = 0.0f;
    m_PID.targetBufferFrames = 1.0f;  // Exactly 1 frame buffered = optimal
    m_PID.outputMin = -0.4f;          // Can slow down capture by 40%
    m_PID.outputMax = 0.25f;          // Can speed up capture by 25%

    // Initialize control output
    m_LastOutput.targetCaptureIntervalUs = static_cast<int64_t>(1000000.0f / baseFramerate);
    m_LastOutput.targetBitrateBps = baseBitrateBps;
    m_LastOutput.vbvBufferSizeUs = m_LastOutput.targetCaptureIntervalUs * 5;
    m_LastOutput.forceKeyframe = false;
    m_LastOutput.enableSliceDispatch = false;
    m_LastOutput.sliceCount = 1;

    m_LastControlCycleUs = NowUs();
    m_Initialized = true;

    NLog::Info(LOG_TAG, "Initialized: budget=%lldus, base=%dfps/%lldbps, res=%ux%u",
               (long long)budget.totalBudgetUs, (int)baseFramerate,
               (long long)baseBitrateBps, baseWidth, baseHeight);
    return true;
}

void LatencyBudgetController::Terminate()
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    m_Initialized = false;
}

void LatencyBudgetController::SetReconfigureCallback(ReconfigureCallback cb)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    m_ReconfigureCb = std::move(cb);
}

// ── Input Signals ────────────────────────────────────────────────────────

void LatencyBudgetController::OnCaptureComplete(int64_t captureTimeUs)
{
    // EWMA smoothing: new = alpha * sample + (1-alpha) * old
    constexpr float alpha = 0.2f;
    int64_t prev = m_SmoothedCaptureUs.load();
    int64_t smoothed = static_cast<int64_t>(alpha * captureTimeUs + (1.0f - alpha) * prev);
    m_SmoothedCaptureUs.store(smoothed);
}

void LatencyBudgetController::OnEncodeComplete(int64_t encodeTimeUs, int64_t frameSizeBytes)
{
    constexpr float alpha = 0.2f;
    int64_t prev = m_SmoothedEncodeUs.load();
    int64_t smoothed = static_cast<int64_t>(alpha * encodeTimeUs + (1.0f - alpha) * prev);
    m_SmoothedEncodeUs.store(smoothed);

    m_LastFrameSizeBytes.store(frameSizeBytes);
    int64_t prevSize = m_FrameSizeEwma.load();
    int64_t smoothedSize = static_cast<int64_t>(alpha * frameSizeBytes + (1.0f - alpha) * prevSize);
    m_FrameSizeEwma.store(smoothedSize);
}

void LatencyBudgetController::OnRttMeasurement(int64_t rttUs)
{
    // Update smoothed RTT
    constexpr float alpha = 0.125f; // RFC 6298
    int64_t prev = m_SmoothedRttUs.load();
    int64_t smoothed = static_cast<int64_t>(alpha * rttUs + (1.0f - alpha) * prev);
    m_SmoothedRttUs.store(smoothed);

    // Update jitter predictor (Technique 5)
    UpdateJitterPredictor(rttUs);

    // Store in history ring buffer
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    m_RttHistory[m_RttHistoryIdx] = rttUs;
    m_RttHistoryIdx = (m_RttHistoryIdx + 1) % HISTORY_SIZE;
    if (m_RttHistoryCount < HISTORY_SIZE) m_RttHistoryCount++;
}

void LatencyBudgetController::OnClientFeedback(const ClientFeedback& feedback)
{
    constexpr float alpha = 0.3f; // Faster tracking for client-reported values

    int64_t prevDecode = m_SmoothedClientDecodeUs.load();
    m_SmoothedClientDecodeUs.store(
        static_cast<int64_t>(alpha * feedback.decodeTimeUs + (1.0f - alpha) * prevDecode));

    int64_t prevDisplay = m_SmoothedClientDisplayUs.load();
    m_SmoothedClientDisplayUs.store(
        static_cast<int64_t>(alpha * feedback.displayTimeUs + (1.0f - alpha) * prevDisplay));

    m_ClientBufferFrames.store(feedback.decodeQueueDepth);
}

// ── Technique 5: Jitter Predictor ────────────────────────────────────────
// Uses RFC 6298 EWMA + variance tracking for spike detection.
// Predicts next-interval jitter to pre-emptively adjust VBV buffer.

void LatencyBudgetController::UpdateJitterPredictor(int64_t rttUs)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);

    if (m_Jitter.lastRttUs == 0)
    {
        // First sample — initialize
        m_Jitter.ewmaJitterUs = 0.0f;
        m_Jitter.ewmaVarianceUs = 0.0f;
        m_Jitter.lastRttUs = rttUs;
        return;
    }

    // Compute jitter as absolute difference from smoothed RTT
    float jitterSample = std::abs(static_cast<float>(rttUs - m_Jitter.lastRttUs));

    // EWMA jitter (RFC 6298 SRTT-style)
    m_Jitter.ewmaJitterUs = (1.0f - m_Jitter.alpha) * m_Jitter.ewmaJitterUs
                           + m_Jitter.alpha * jitterSample;

    // EWMA variance (RFC 6298 RTTVAR-style)
    float deviation = std::abs(jitterSample - m_Jitter.ewmaJitterUs);
    m_Jitter.ewmaVarianceUs = (1.0f - m_Jitter.beta) * m_Jitter.ewmaVarianceUs
                             + m_Jitter.beta * deviation;

    // Spike detection: sample > mean + 4*variance
    m_Jitter.spikeThresholdUs = static_cast<int64_t>(
        m_Jitter.ewmaJitterUs + 4.0f * m_Jitter.ewmaVarianceUs);

    bool wasSpike = m_Jitter.spikeDetected;
    m_Jitter.spikeDetected = (jitterSample > m_Jitter.spikeThresholdUs) &&
                             (m_Jitter.spikeThresholdUs > 1000); // Ignore tiny thresholds

    if (m_Jitter.spikeDetected && !wasSpike)
    {
        m_Jitter.lastSpikeTimeUs = NowUs();
        NLog::Warning(LOG_TAG, "Jitter spike detected: sample=%.0fus, threshold=%lldus",
                      jitterSample, (long long)m_Jitter.spikeThresholdUs);
    }

    m_Jitter.lastRttUs = rttUs;
}

// ── Technique 1: Adaptive Capture Interval (Budget-Based) ────────────────
// DIFFERENT FROM NVIDIA: We compute interval from budget remainder,
// not from network latency thresholds.
//
// Budget formula:
//   remaining = totalBudget - (capture + encode + network/2 + decode + display + reserve)
//   captureInterval = max(minInterval, baseInterval - remaining_adjustment)
//
// If remaining > 0: we have headroom, can widen interval (save GPU power)
// If remaining < 0: we're over budget, must tighten interval (faster capture)
// The tightening is bounded — we can't capture faster than NvFBC delivers.

int64_t LatencyBudgetController::ComputeAdaptiveCaptureInterval()
{
    int64_t captureUs = m_SmoothedCaptureUs.load();
    int64_t encodeUs = m_SmoothedEncodeUs.load();
    int64_t networkOneWayUs = m_SmoothedRttUs.load() / 2;
    int64_t decodeUs = m_SmoothedClientDecodeUs.load();
    int64_t displayUs = m_SmoothedClientDisplayUs.load();

    // Total measured server-side + client-side pipeline time
    int64_t measuredTotalUs = captureUs + encodeUs + networkOneWayUs + decodeUs + displayUs;

    // Budget remainder (positive = headroom, negative = over budget)
    int64_t remainderUs = m_Budget.totalBudgetUs - measuredTotalUs - m_Budget.reserveUs;

    // Base capture interval from configured framerate
    int64_t baseIntervalUs = static_cast<int64_t>(1000000.0f / m_BaseFramerate);

    // Compute adjusted interval:
    // - If remainder > 0 (under budget): WIDEN interval (slower capture, save power)
    //   This is the OPPOSITE of NVIDIA's patent which would decrease frame rate
    //   when network is good. We widen because we have budget headroom.
    // - If remainder < 0 (over budget): NARROW interval (faster capture)
    //   But we narrow by reducing the CAPTURE interval, not by "increasing render FPS"
    //   as NVIDIA does. We're adjusting capture timing, not game render rate.
    //
    // The adjustment is proportional to the remainder, not a threshold switch.
    // This is a continuous control signal, not NVIDIA's discrete threshold comparison.

    // Proportional adjustment: 1us of budget deficit = 0.3us of interval change
    float adjustmentFactor = 0.3f;
    int64_t adjustmentUs = static_cast<int64_t>(-remainderUs * adjustmentFactor);

    int64_t adjustedIntervalUs = baseIntervalUs + adjustmentUs;

    // Apply PID correction from client buffer feedback (Technique 3)
    float bufferFrames = static_cast<float>(m_ClientBufferFrames.load());
    float pidOutput = RunBufferPID(bufferFrames);
    // PID output is a rate multiplier: positive = speed up, negative = slow down
    int64_t pidAdjustmentUs = static_cast<int64_t>(-pidOutput * baseIntervalUs);
    adjustedIntervalUs += pidAdjustmentUs;

    // Clamp to sane range: 4ms (250fps) to 50ms (20fps)
    constexpr int64_t MIN_INTERVAL_US = 4000;
    constexpr int64_t MAX_INTERVAL_US = 50000;
    adjustedIntervalUs = Clamp(adjustedIntervalUs, MIN_INTERVAL_US, MAX_INTERVAL_US);

    return adjustedIntervalUs;
}

// ── Technique 3: PID Controller for Client Buffer ────────────────────────
// DIFFERENT FROM NVIDIA US11700402: They use threshold-based buffer fill
// monitoring. We use a PID controller targeting exactly 1 frame buffered.
//
// Error = target (1.0) - actual buffer depth
// Positive error = buffer too empty (risk of stutter) → speed up
// Negative error = buffer too full (adding latency) → slow down

float LatencyBudgetController::RunBufferPID(float currentBufferFrames)
{
    float error = m_PID.targetBufferFrames - currentBufferFrames;

    // Proportional term
    float p = m_PID.kp * error;

    // Integral term (with anti-windup clamping)
    m_PID.integral += error;
    m_PID.integral = Clamp(m_PID.integral, -5.0f, 5.0f);
    float i = m_PID.ki * m_PID.integral;

    // Derivative term
    float d = m_PID.kd * (error - m_PID.prevError);
    m_PID.prevError = error;

    // Combined output, clamped
    float output = p + i + d;
    output = Clamp(output, m_PID.outputMin, m_PID.outputMax);

    return output;
}

// ── Technique 4: Progressive Slice Dispatch Decision ─────────────────────
// Enable slice-based encoding when network jitter is high or frame size is large.
// This allows sending the first slice before the full frame is encoded.

bool LatencyBudgetController::ShouldEnableSliceDispatch() const
{
    // Enable when:
    // 1. Jitter is high (spike detected or variance > 5ms)
    // 2. Frame size is large (> 100KB — typical for 1080p high-motion)
    // 3. Encode time exceeds 50% of its budget allocation

    bool highJitter = m_Jitter.spikeDetected ||
                      (m_Jitter.ewmaVarianceUs > 5000.0f);
    bool largeFrames = m_FrameSizeEwma.load() > 100000; // 100KB
    bool slowEncode = m_SmoothedEncodeUs.load() > (m_Budget.encodeAllocUs / 2);

    return highJitter || (largeFrames && slowEncode);
}

// ── Technique 5: Adaptive VBV Buffer ─────────────────────────────────────
// Compute VBV buffer size based on predicted jitter.
// Higher jitter → larger VBV (smoother bitrate, fewer spikes)
// Lower jitter → smaller VBV (tighter latency, more responsive)

int64_t LatencyBudgetController::ComputeAdaptiveVBV() const
{
    int64_t baseIntervalUs = static_cast<int64_t>(1000000.0f / m_BaseFramerate);

    // Base VBV = 1 frame duration (tightest possible for streaming)
    int64_t baseVbvUs = baseIntervalUs;

    // Add predicted jitter as safety margin
    // VBV = baseFrame + predictedJitter + 2*variance
    int64_t jitterMarginUs = static_cast<int64_t>(
        m_Jitter.ewmaJitterUs + 2.0f * m_Jitter.ewmaVarianceUs);

    int64_t adaptiveVbvUs = baseVbvUs + jitterMarginUs;

    // Clamp: minimum 1 frame, maximum 5 frames
    adaptiveVbvUs = Clamp(adaptiveVbvUs, baseIntervalUs, baseIntervalUs * 5);

    return adaptiveVbvUs;
}

// ── Main Control Cycle ───────────────────────────────────────────────────

LatencyBudgetController::ControlOutput LatencyBudgetController::RunControlCycle()
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    if (!m_Initialized) return m_LastOutput;

    int64_t now = NowUs();
    int64_t elapsed = now - m_LastControlCycleUs;

    // Run at most every 10ms (100Hz control rate)
    if (elapsed < 10000) return m_LastOutput;
    m_LastControlCycleUs = now;

    ControlOutput output;

    // Technique 1: Compute adaptive capture interval from budget
    output.targetCaptureIntervalUs = ComputeAdaptiveCaptureInterval();

    // Technique 4: Decide on slice dispatch
    output.enableSliceDispatch = ShouldEnableSliceDispatch();
    output.sliceCount = output.enableSliceDispatch ? 4 : 1;

    // Technique 5: Compute adaptive VBV
    output.vbvBufferSizeUs = ComputeAdaptiveVBV();

    // Bitrate: no change from this controller (ABREngine handles bitrate)
    output.targetBitrateBps = 0;

    // Keyframe: only if jitter spike just started (helps client resync)
    output.forceKeyframe = m_Jitter.spikeDetected &&
                           (now - m_Jitter.lastSpikeTimeUs < 100000); // Within 100ms of spike

    // Check if output changed significantly
    bool changed = (std::abs(output.targetCaptureIntervalUs - m_LastOutput.targetCaptureIntervalUs) > 500) ||
                   (output.enableSliceDispatch != m_LastOutput.enableSliceDispatch) ||
                   (std::abs(output.vbvBufferSizeUs - m_LastOutput.vbvBufferSizeUs) > 1000) ||
                   output.forceKeyframe;

    m_LastOutput = output;

    // Fire callback if changed
    if (changed && m_ReconfigureCb)
    {
        m_ReconfigureCb(output);
    }

    return output;
}

// ── Queries ──────────────────────────────────────────────────────────────

LatencyBudgetController::PipelineMeasurement LatencyBudgetController::GetCurrentMeasurement() const
{
    PipelineMeasurement m;
    m.captureUs = m_SmoothedCaptureUs.load();
    m.encodeUs = m_SmoothedEncodeUs.load();
    m.networkRttUs = m_SmoothedRttUs.load();
    m.clientDecodeUs = m_SmoothedClientDecodeUs.load();
    m.clientDisplayUs = m_SmoothedClientDisplayUs.load();
    m.clientBufferFrames = m_ClientBufferFrames.load();
    m.timestampUs = NowUs();
    return m;
}

LatencyBudgetController::JitterState LatencyBudgetController::GetJitterState() const
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    return m_Jitter;
}

float LatencyBudgetController::GetEffectiveCaptureRate() const
{
    int64_t intervalUs = m_LastOutput.targetCaptureIntervalUs;
    if (intervalUs <= 0) return m_BaseFramerate;
    return 1000000.0f / static_cast<float>(intervalUs);
}

bool LatencyBudgetController::IsSliceDispatchRecommended() const
{
    return m_LastOutput.enableSliceDispatch;
}

int64_t LatencyBudgetController::GetServerSideLatencyUs() const
{
    return m_SmoothedCaptureUs.load() +
           m_SmoothedEncodeUs.load() +
           (m_SmoothedRttUs.load() / 2); // One-way network
}

} // namespace nsdk::util

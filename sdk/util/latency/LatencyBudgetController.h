/*
 * NimbusStream SDK — Latency Budget Controller
 *
 * Implements 5 server-side latency reduction techniques inspired by (but legally
 * distinct from) NVIDIA GeForce NOW's patented approaches:
 *
 * 1. ADAPTIVE CAPTURE RATE GOVERNOR (vs NVIDIA US10616086B2 "frame rate control")
 *    NVIDIA: Caps render FPS to create "latency surplus" for network transit.
 *    Ours: Allocates a total latency budget across pipeline stages. When network
 *    consumes more budget, capture interval is widened to maintain total budget.
 *    Key difference: We use budget allocation (not surplus creation), and we
 *    adjust capture rate (not game render rate) since we capture an external app.
 *
 * 2. ZERO-COPY CAPTURE-TO-ENCODE REGISTRATION (vs NVIDIA NvFBC_HW_ENC)
 *    NVIDIA: NvFBC_HW_ENC mode feeds frames directly into NVENC hardware.
 *    Ours: Register NvFBC's output CUdeviceptr directly with NVENC via
 *    NvEncRegisterResource at session start, then NvEncMapInputResource per-frame.
 *    Eliminates the cuMemcpy2D in VideoEncodeEngine::SubmitFrame().
 *    Key difference: We use CUDA capture mode (more flexible) with direct
 *    registration, not the opaque HW_ENC mode.
 *
 * 3. CLIENT DECODE BUFFER FEEDBACK LOOP (vs NVIDIA US11700402 "stutter reduction")
 *    NVIDIA: Monitors client frame buffer fill level, adjusts server render rate.
 *    Ours: Client reports decode queue depth + display timing via DataChannel.
 *    Server uses a PID controller to adjust encode submission rate, keeping
 *    client buffer at exactly 1 frame (not 0 = stutter, not 2+ = latency).
 *    Key difference: PID control (not threshold-based), targets 1-frame buffer
 *    (not "optimal fill level"), uses DataChannel (not proprietary protocol).
 *
 * 4. PROGRESSIVE ENCODE DISPATCH (vs Sony US20220401835 "overlapping scan-in")
 *    Sony/industry: Encode slices as scanlines arrive, transmit before full frame.
 *    Ours: Split frame into N horizontal slices, encode each independently,
 *    dispatch each slice's RTP packets immediately after that slice encodes.
 *    Uses NVENC's slice-mode encoding (NV_ENC_CONFIG::sliceMode).
 *    Key difference: We use NVENC's native slice API (not scanline-level overlap),
 *    and dispatch at slice granularity over WebRTC (not raw UDP).
 *
 * 5. NETWORK JITTER PREDICTOR (vs NVIDIA's adaptive approach)
 *    NVIDIA: Reacts to measured network conditions.
 *    Ours: Predicts next-interval jitter using exponential smoothing + spike
 *    detection. Pre-emptively adjusts encode parameters BEFORE congestion hits.
 *    Key difference: Predictive (not reactive), uses EWMA with spike detection
 *    (not windowed averages), adjusts VBV buffer size (not just bitrate/FPS).
 *
 * Integration points:
 *   - ABREngine: LatencyBudgetController feeds adjusted targets to ABR
 *   - AVStreamer: Capture rate governed by this controller
 *   - VideoEncodeEngine: Zero-copy path + slice dispatch
 *   - WebRTCServerSessionImpl: Client feedback channel
 *
 * Namespace: nsdk::util
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>
#include <atomic>
#include <mutex>
#include <chrono>
#include <functional>
#include <array>

namespace nsdk::util
{
    class LatencyBudgetController
    {
    public:
        // ── Latency Budget Allocation ────────────────────────────────────
        // Total budget is split across pipeline stages. Each stage has a
        // measured actual and an allocated target. When one stage exceeds
        // its allocation, others are compressed to maintain total budget.
        struct BudgetAllocation
        {
            int64_t totalBudgetUs       = 50000;  // 50ms total input-to-photon target
            int64_t captureAllocUs      = 2000;   // 2ms for NvFBC capture
            int64_t encodeAllocUs       = 5000;   // 5ms for NVENC encode
            int64_t networkAllocUs      = 25000;  // 25ms for network RTT/2
            int64_t decodeAllocUs       = 5000;   // 5ms for client decode
            int64_t displayAllocUs      = 8000;   // 8ms for client display
            int64_t reserveUs           = 5000;   // 5ms safety margin
        };

        // ── Measured Pipeline Latencies ───────────────────────────────────
        struct PipelineMeasurement
        {
            int64_t captureUs           = 0;      // NvFBC grab time
            int64_t encodeUs            = 0;      // NVENC encode time
            int64_t networkRttUs        = 0;      // Full RTT (DataChannel ping/pong)
            int64_t clientDecodeUs      = 0;      // Reported by client
            int64_t clientDisplayUs     = 0;      // Reported by client
            int64_t clientBufferFrames  = 0;      // Frames queued at client decoder
            int64_t timestampUs         = 0;      // When this measurement was taken
        };

        // ── Client Feedback Report ───────────────────────────────────────
        // Sent by client via DataChannel every frame or every N ms.
        struct ClientFeedback
        {
            int64_t decodeQueueDepth    = 0;      // Frames waiting in decode buffer
            int64_t decodeTimeUs        = 0;      // Last frame decode duration
            int64_t displayTimeUs       = 0;      // Last frame display/present duration
            int64_t clientTimestampUs   = 0;      // Client's monotonic clock
            int64_t lastFramePtsUs      = 0;      // PTS of last displayed frame
            float   displayRefreshHz    = 60.0f;  // Client display refresh rate
        };

        // ── Controller Output ────────────────────────────────────────────
        // Applied to the pipeline after each control cycle.
        struct ControlOutput
        {
            int64_t targetCaptureIntervalUs = 16667; // Capture interval (1/fps in us)
            int64_t targetBitrateBps        = 0;     // Adjusted bitrate (0 = no change)
            int64_t vbvBufferSizeUs         = 0;     // VBV buffer in time units
            bool    forceKeyframe           = false;  // Request IDR
            bool    enableSliceDispatch     = false;  // Use progressive slice sending
            int32_t sliceCount              = 1;      // Number of encode slices
        };

        // ── Jitter Prediction State ──────────────────────────────────────
        struct JitterState
        {
            float   ewmaJitterUs        = 0.0f;   // Exponentially weighted moving avg
            float   ewmaVarianceUs      = 0.0f;   // Variance for spike detection
            float   alpha               = 0.125f; // EWMA smoothing factor (RFC 6298)
            float   beta                = 0.25f;  // Variance smoothing factor
            int64_t lastRttUs           = 0;
            int64_t spikeThresholdUs    = 0;      // 4x variance = spike
            bool    spikeDetected       = false;
            int64_t lastSpikeTimeUs     = 0;
        };

        // ── PID Controller for Client Buffer ─────────────────────────────
        struct PIDState
        {
            float   kp                  = 0.5f;   // Proportional gain
            float   ki                  = 0.1f;   // Integral gain
            float   kd                  = 0.2f;   // Derivative gain
            float   integral            = 0.0f;   // Accumulated error
            float   prevError           = 0.0f;   // Previous error for derivative
            float   targetBufferFrames  = 1.0f;   // Target: exactly 1 frame buffered
            float   outputMin           = -0.5f;  // Max slowdown factor
            float   outputMax           = 0.3f;   // Max speedup factor
        };

        // ── Callbacks ────────────────────────────────────────────────────
        using ReconfigureCallback = std::function<void(const ControlOutput& output)>;

    public:
        LatencyBudgetController();
        ~LatencyBudgetController();

        /// Initialize with budget allocation and base streaming parameters.
        bool Init(const BudgetAllocation& budget, int64_t baseBitrateBps,
                  float baseFramerate, uint32_t baseWidth, uint32_t baseHeight);

        /// Terminate and reset state.
        void Terminate();

        /// Set callback for when control output changes.
        void SetReconfigureCallback(ReconfigureCallback cb);

        // ── Input Signals ────────────────────────────────────────────────

        /// Called after each NvFBC capture with measured capture time.
        void OnCaptureComplete(int64_t captureTimeUs);

        /// Called after each NVENC encode with measured encode time.
        void OnEncodeComplete(int64_t encodeTimeUs, int64_t frameSizeBytes);

        /// Called when RTT measurement arrives (DataChannel ping/pong).
        void OnRttMeasurement(int64_t rttUs);

        /// Called when client sends feedback report via DataChannel.
        void OnClientFeedback(const ClientFeedback& feedback);

        /// Called every control cycle (typically every 100ms or every frame).
        /// Returns the current control output.
        ControlOutput RunControlCycle();

        // ── Queries ──────────────────────────────────────────────────────

        /// Get current pipeline measurement snapshot.
        PipelineMeasurement GetCurrentMeasurement() const;

        /// Get current jitter prediction state.
        JitterState GetJitterState() const;

        /// Get the effective capture FPS after budget adjustment.
        float GetEffectiveCaptureRate() const;

        /// Is the controller recommending slice-based dispatch?
        bool IsSliceDispatchRecommended() const;

        /// Get total measured pipeline latency (capture + encode + network/2).
        int64_t GetServerSideLatencyUs() const;

    private:
        // ── Internal Methods ─────────────────────────────────────────────

        /// Technique 1: Compute adjusted capture interval based on budget.
        int64_t ComputeAdaptiveCaptureInterval();

        /// Technique 3: Run PID controller for client buffer management.
        float RunBufferPID(float currentBufferFrames);

        /// Technique 5: Update jitter predictor with new RTT sample.
        void UpdateJitterPredictor(int64_t rttUs);

        /// Determine if progressive slice dispatch should be enabled.
        bool ShouldEnableSliceDispatch() const;

        /// Compute VBV buffer size based on jitter prediction.
        int64_t ComputeAdaptiveVBV() const;

        /// Clamp value to range.
        template <typename T>
        static T Clamp(T value, T minVal, T maxVal)
        {
            return (value < minVal) ? minVal : (value > maxVal) ? maxVal : value;
        }

        static int64_t NowUs();

    private:
        mutable std::recursive_mutex m_Guard;
        bool                    m_Initialized = false;

        // Configuration
        BudgetAllocation        m_Budget;
        int64_t                 m_BaseBitrateBps = 0;
        float                   m_BaseFramerate = 60.0f;
        uint32_t                m_BaseWidth = 1920;
        uint32_t                m_BaseHeight = 1080;

        // Measured state (EWMA-smoothed)
        std::atomic<int64_t>    m_SmoothedCaptureUs{0};
        std::atomic<int64_t>    m_SmoothedEncodeUs{0};
        std::atomic<int64_t>    m_SmoothedRttUs{0};
        std::atomic<int64_t>    m_SmoothedClientDecodeUs{0};
        std::atomic<int64_t>    m_SmoothedClientDisplayUs{0};
        std::atomic<int64_t>    m_ClientBufferFrames{1};

        // Jitter predictor (Technique 5)
        JitterState             m_Jitter;

        // PID controller (Technique 3)
        PIDState                m_PID;

        // Control output
        ControlOutput           m_LastOutput;
        int64_t                 m_LastControlCycleUs = 0;

        // Callback
        ReconfigureCallback     m_ReconfigureCb;

        // History for trend detection
        static constexpr int    HISTORY_SIZE = 32;
        std::array<int64_t, HISTORY_SIZE> m_RttHistory{};
        int                     m_RttHistoryIdx = 0;
        int                     m_RttHistoryCount = 0;

        // Frame size tracking for bandwidth estimation
        std::atomic<int64_t>    m_LastFrameSizeBytes{0};
        std::atomic<int64_t>    m_FrameSizeEwma{0};
    };

} // namespace nsdk::util

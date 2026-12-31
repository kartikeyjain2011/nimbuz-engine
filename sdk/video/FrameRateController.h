/*
 * NimbusStream SDK — Adaptive Frame Rate Controller
 *
 * AMD ref: sdk/video/ (frame pacing logic embedded in pipeline)
 * Namespace: nsdk::video
 *
 * Controls capture frame rate with adaptive backpressure.
 * When the encoder falls behind (encode duration exceeds frame interval),
 * the effective FPS is reduced to prevent frame queue buildup.
 *
 * Uses std::chrono::high_resolution_clock for sub-millisecond timing.
 *
 * GPU: NVIDIA (NvFBC + NVENC)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "Defines.h"
#include "transports/transport-common/CodecDescriptor.h"

#include <chrono>
#include <cstdint>
#include <mutex>

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // FrameRateController — adaptive FPS limiter with encode backpressure
    //
    // The capture loop calls ShouldCapture() before each grab. If the
    // target interval has not elapsed, it returns false and the capture
    // is skipped. After each encode completes, OnFrameEncoded() is called
    // with the encode duration; if encoding consistently takes longer than
    // the frame interval, the effective FPS is reduced automatically.
    //
    // This prevents the NvFBC → NVENC pipeline from overloading when the
    // GPU encoder is saturated (e.g., high-resolution + high-bitrate).
    // ─────────────────────────────────────────────────────────────────────────

    class FrameRateController
    {
    public:
        /// @param targetFPS  Desired capture frame rate (e.g., 60)
        explicit FrameRateController(uint32_t targetFPS);
        ~FrameRateController() = default;

        FrameRateController(const FrameRateController&) = delete;
        FrameRateController& operator=(const FrameRateController&) = delete;

        /// Returns true if enough time has elapsed since the last capture.
        /// Updates m_LastCaptureTime on true.
        bool ShouldCapture();

        /// Called after each frame is encoded. Adjusts timing based on
        /// encode backpressure — if encodeDuration exceeds the frame
        /// interval, effective FPS is reduced.
        /// @param encodeDuration  Time spent encoding in microseconds (npts)
        void OnFrameEncoded(npts encodeDuration);

        /// Change the target FPS at runtime.
        void SetTargetFPS(uint32_t fps);

        /// @return The configured target FPS.
        uint32_t GetTargetFPS() const;

        /// @return The current effective FPS (may be lower than target
        ///         due to encode backpressure).
        float GetEffectiveFPS() const;

    private:
        using Clock     = std::chrono::high_resolution_clock;
        using TimePoint = Clock::time_point;
        using Duration  = std::chrono::microseconds;

        uint32_t        m_TargetFPS;
        TimePoint       m_LastCaptureTime;
        float           m_EncodeBackpressure;   // Running average of encode/interval ratio
        float           m_EffectiveFPS;

        mutable std::recursive_mutex m_Guard;
    };

} // namespace nsdk::video

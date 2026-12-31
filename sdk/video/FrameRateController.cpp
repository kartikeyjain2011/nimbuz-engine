/*
 * NimbusStream SDK — Adaptive Frame Rate Controller (Implementation)
 *
 * AMD ref: sdk/video/ (frame pacing logic embedded in pipeline)
 * Namespace: nsdk::video
 *
 * GPU: NVIDIA (NvFBC + NVENC)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "FrameRateController.h"

#include <algorithm>

namespace nsdk::video
{
    // Exponential moving average weight for backpressure smoothing.
    // Lower values = slower adaptation, less jitter.
    static constexpr float BACKPRESSURE_ALPHA = 0.15f;

    // Minimum effective FPS floor — never drop below this regardless
    // of encode backpressure.
    static constexpr float MIN_EFFECTIVE_FPS = 10.0f;

    FrameRateController::FrameRateController(uint32_t targetFPS)
        : m_TargetFPS(targetFPS > 0 ? targetFPS : 60)
        , m_LastCaptureTime(Clock::now())
        , m_EncodeBackpressure(0.0f)
        , m_EffectiveFPS(static_cast<float>(targetFPS > 0 ? targetFPS : 60))
    {
    }

    bool FrameRateController::ShouldCapture()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        const auto now = Clock::now();
        const auto elapsed = std::chrono::duration_cast<Duration>(now - m_LastCaptureTime);

        // Frame interval based on effective FPS (accounts for backpressure)
        const int64_t intervalUs = (m_EffectiveFPS > 0.0f)
            ? static_cast<int64_t>(1'000'000.0f / m_EffectiveFPS)
            : 16'667; // fallback to ~60fps

        if (elapsed.count() < intervalUs)
        {
            return false;
        }

        m_LastCaptureTime = now;
        return true;
    }

    void FrameRateController::OnFrameEncoded(npts encodeDuration)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_TargetFPS == 0)
        {
            return;
        }

        const float targetIntervalUs = 1'000'000.0f / static_cast<float>(m_TargetFPS);

        // Ratio of encode time to frame interval. >1.0 means encoder is behind.
        const float pressure = static_cast<float>(encodeDuration) / targetIntervalUs;

        // Exponential moving average of backpressure
        m_EncodeBackpressure = (BACKPRESSURE_ALPHA * pressure)
                             + ((1.0f - BACKPRESSURE_ALPHA) * m_EncodeBackpressure);

        // If backpressure exceeds 1.0, reduce effective FPS proportionally
        if (m_EncodeBackpressure > 1.0f)
        {
            m_EffectiveFPS = static_cast<float>(m_TargetFPS) / m_EncodeBackpressure;
            m_EffectiveFPS = std::max(m_EffectiveFPS, MIN_EFFECTIVE_FPS);
        }
        else
        {
            // Gradually recover toward target FPS
            m_EffectiveFPS = std::min(
                m_EffectiveFPS + (static_cast<float>(m_TargetFPS) * BACKPRESSURE_ALPHA),
                static_cast<float>(m_TargetFPS));
        }
    }

    void FrameRateController::SetTargetFPS(uint32_t fps)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        m_TargetFPS = (fps > 0) ? fps : 60;
        m_EffectiveFPS = static_cast<float>(m_TargetFPS);
        m_EncodeBackpressure = 0.0f;
    }

    uint32_t FrameRateController::GetTargetFPS() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_TargetFPS;
    }

    float FrameRateController::GetEffectiveFPS() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_EffectiveFPS;
    }

} // namespace nsdk::video

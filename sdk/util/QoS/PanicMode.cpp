/*
 * NimbusStream SDK — QoS Panic Mode Handler (Implementation)
 * Namespace: nsdk::util
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "PanicMode.h"

namespace nsdk::util
{
    static int64_t NowUs()
    {
        auto now = std::chrono::steady_clock::now();
        return std::chrono::duration_cast<std::chrono::microseconds>(
            now.time_since_epoch()).count();
    }

    PanicMode::PanicMode() = default;
    PanicMode::~PanicMode() = default;

    void PanicMode::Init(const Config& config)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Config = config;
        m_State = {};
    }

    void PanicMode::SetCallback(PanicCallback callback)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Callback = std::move(callback);
    }

    void PanicMode::EnterPanic(PanicReason reason, int64_t currentBitrate, float currentFps)
    {
        PanicCallback cb;
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            if (m_State.active) return; // Already in panic

            m_State.active = true;
            m_State.reason = reason;
            m_State.enteredTimeUs = NowUs();
            m_State.prePanicBitrate = currentBitrate;
            m_State.prePanicFramerate = currentFps;
            m_State.targetBitrate = m_Config.panicBitrate;
            m_State.targetFramerate = m_Config.panicFramerate;
            m_LastRecoveryStepUs = 0;
            cb = m_Callback;
        }

        if (cb) cb(true, reason);
    }

    void PanicMode::ExitPanic()
    {
        PanicCallback cb;
        PanicReason reason;
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            if (!m_State.active) return;

            reason = m_State.reason;
            m_State = {};
            cb = m_Callback;
        }

        if (cb) cb(false, reason);
    }

    bool PanicMode::EvaluateRecovery(int64_t nowUs, int64_t* newBitrate, float* newFps)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (!m_State.active) return false;

        // Wait for recovery delay after entering panic
        int64_t elapsed = nowUs - m_State.enteredTimeUs;
        if (elapsed < m_Config.recoveryDelayUs) return false;

        // Check if enough time has passed since last recovery step
        if (m_LastRecoveryStepUs > 0 &&
            (nowUs - m_LastRecoveryStepUs) < m_Config.recoveryStepUs)
        {
            return false;
        }

        m_LastRecoveryStepUs = nowUs;

        // Step bitrate toward pre-panic level
        bool changed = false;
        if (m_State.targetBitrate < m_State.prePanicBitrate)
        {
            int64_t step = static_cast<int64_t>(
                static_cast<double>(m_State.prePanicBitrate) * m_Config.recoveryBitrateStep);
            m_State.targetBitrate += step;
            if (m_State.targetBitrate > m_State.prePanicBitrate)
            {
                m_State.targetBitrate = m_State.prePanicBitrate;
            }
            changed = true;
        }

        // Step framerate toward pre-panic level
        if (m_State.targetFramerate < m_State.prePanicFramerate)
        {
            m_State.targetFramerate += m_Config.recoveryFpsStep;
            if (m_State.targetFramerate > m_State.prePanicFramerate)
            {
                m_State.targetFramerate = m_State.prePanicFramerate;
            }
            changed = true;
        }

        if (newBitrate) *newBitrate = m_State.targetBitrate;
        if (newFps) *newFps = m_State.targetFramerate;

        // If fully recovered, exit panic
        if (m_State.targetBitrate >= m_State.prePanicBitrate &&
            m_State.targetFramerate >= m_State.prePanicFramerate)
        {
            m_State.active = false;
            m_State.reason = PanicReason::NONE;
        }

        return changed;
    }

    bool PanicMode::IsActive() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_State.active;
    }

    PanicMode::PanicState PanicMode::GetState() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_State;
    }

    PanicMode::PanicReason PanicMode::GetReason() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_State.reason;
    }

} // namespace nsdk::util

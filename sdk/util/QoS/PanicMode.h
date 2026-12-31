/*
 * NimbusStream SDK — QoS Panic Mode Handler
 * AMD ref: sdk/util/QoS/ (ssdk::util::QoS panic logic)
 * Namespace: nsdk::util
 *
 * Emergency quality reduction when streaming conditions degrade
 * severely. Drops to minimum bitrate/resolution/framerate to
 * maintain connection, then gradually recovers.
 *
 * Panic triggers (match AMD):
 *   - NO_CLIENT_DATA: No stats from client for N seconds
 *   - TOO_MANY_IDR_REQUESTS: Client requesting excessive IDRs
 *   - CLIENT_CANT_KEEP_UP: Decoder queue overflow
 *   - NETWORK_CONGESTION: Sustained packet loss > threshold
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>
#include <mutex>
#include <memory>
#include <functional>
#include <chrono>

namespace nsdk::util
{
    class PanicMode
    {
    public:
        typedef std::shared_ptr<PanicMode> Ptr;

        enum class PanicReason
        {
            NONE,
            NO_CLIENT_DATA,
            TOO_MANY_IDR_REQUESTS,
            CLIENT_CANT_KEEP_UP,
            NETWORK_CONGESTION
        };

        struct Config
        {
            int64_t     panicBitrate        = 500'000;      // 500 Kbps floor
            float       panicFramerate      = 15.0f;        // 15 FPS floor
            int64_t     recoveryDelayUs     = 5'000'000;    // 5s before recovery starts
            int64_t     recoveryStepUs      = 2'000'000;    // 2s between recovery steps
            float       recoveryBitrateStep = 0.25f;        // 25% bitrate increase per step
            float       recoveryFpsStep     = 5.0f;         // 5 FPS increase per step
        };

        struct PanicState
        {
            bool        active              = false;
            PanicReason reason              = PanicReason::NONE;
            int64_t     enteredTimeUs       = 0;
            int64_t     targetBitrate       = 0;
            float       targetFramerate     = 0.0f;
            int64_t     prePanicBitrate     = 0;
            float       prePanicFramerate   = 0.0f;
        };

        using PanicCallback = std::function<void(bool entered, PanicReason reason)>;

        PanicMode();
        ~PanicMode();

        void Init(const Config& config);
        void SetCallback(PanicCallback callback);

        // ── Panic control ────────────────────────────────────────────────

        /// Enter panic mode with the given reason.
        void EnterPanic(PanicReason reason, int64_t currentBitrate, float currentFps);

        /// Exit panic mode (called when conditions improve).
        void ExitPanic();

        /// Evaluate recovery — call periodically to step back toward normal.
        /// Returns true if recovery step was taken.
        bool EvaluateRecovery(int64_t nowUs, int64_t* newBitrate, float* newFps);

        // ── Queries ──────────────────────────────────────────────────────

        bool IsActive() const;
        PanicState GetState() const;
        PanicReason GetReason() const;
        int64_t GetPanicBitrate() const { return m_Config.panicBitrate; }
        float GetPanicFramerate() const { return m_Config.panicFramerate; }

    private:
        Config              m_Config;
        PanicState          m_State;
        PanicCallback       m_Callback;
        int64_t             m_LastRecoveryStepUs = 0;
        mutable std::recursive_mutex  m_Guard;
    };

} // namespace nsdk::util

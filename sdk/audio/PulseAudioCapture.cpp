/*
 * NimbusStream SDK — PulseAudio Capture Implementation
 * AMD ref: sdk/audio/AudioInput.cpp (ssdk::audio::AudioInput)
 * Namespace: nsdk::audio
 *
 * Full implementation with:
 *   - pa_simple_new() connection in record mode to monitor source
 *   - 48000 Hz, 2 channels, S16LE format (Opus-native, zero resampling)
 *   - 10ms capture frames (960 samples per channel)
 *   - Dedicated capture thread with callback delivery
 *   - Graceful error handling for PulseAudio connection failures
 *   - Microsecond PTS timestamps via steady_clock
 *
 * AMD's AudioInput uses WASAPI on Windows with a similar capture loop:
 *   while (!stop) { GetBuffer → callback → ReleaseBuffer }
 * We follow the same pattern with PulseAudio's simple API.
 *
 * Requires: libpulse-simple
 * Link: -lpulse-simple -lpulse
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#if defined(__linux__) && !defined(__ANDROID__)

#include "PulseAudioCapture.h"
#include "transports/transport-nimbus/NLog.h"

#include <pulse/simple.h>
#include <pulse/error.h>

#include <chrono>
#include <cstring>
#include <vector>

namespace
{
    static constexpr const char* LOG_TAG = "PulseAudioCapture";
}

namespace nsdk::audio
{
    // =========================================================================
    // Constructor / Destructor
    // =========================================================================

    PulseAudioCapture::PulseAudioCapture() = default;

    PulseAudioCapture::~PulseAudioCapture()
    {
        Stop();
    }

    // =========================================================================
    // Configuration
    // =========================================================================

    void PulseAudioCapture::SetCallback(AudioCallback callback)
    {
        m_callback = std::move(callback);
    }

    void PulseAudioCapture::SetSourceName(const std::string& sourceName)
    {
        m_sourceName = sourceName;
    }

    // =========================================================================
    // Start — open PulseAudio connection and launch capture thread
    //
    // AMD: AudioInput::Init opens WASAPI device, sets format, starts thread.
    // We open PulseAudio in the capture thread itself so connection errors
    // are handled on the thread (avoids blocking the caller on PA server).
    // =========================================================================

    bool PulseAudioCapture::Start()
    {
        if (m_running.load(std::memory_order_relaxed))
        {
            NLog::Warning(LOG_TAG, "Capture already running");
            return false;
        }

        if (!m_callback)
        {
            NLog::Error(LOG_TAG, "No callback set — call SetCallback() before Start()");
            return false;
        }

        m_stopRequested.store(false, std::memory_order_relaxed);
        m_captureThread = std::thread(&PulseAudioCapture::CaptureThread, this);
        return true;
    }

    // =========================================================================
    // Stop — signal capture thread to exit and join
    // =========================================================================

    void PulseAudioCapture::Stop()
    {
        m_stopRequested.store(true, std::memory_order_relaxed);

        if (m_captureThread.joinable())
        {
            m_captureThread.join();
        }

        m_running.store(false, std::memory_order_relaxed);
    }

    // =========================================================================
    // CaptureThread — main capture loop
    //
    // AMD pattern (AudioInput::CaptureThread):
    //   1. Open audio device
    //   2. Loop: read frame → deliver via callback → check stop flag
    //   3. Close audio device
    //
    // PulseAudio simple API:
    //   pa_simple_new() → pa_simple_read() loop → pa_simple_free()
    //
    // We capture 10ms frames (960 samples at 48kHz stereo = 3840 bytes).
    // This matches WebRTC's Opus encoder frame size for zero-latency handoff.
    // =========================================================================

    void PulseAudioCapture::CaptureThread()
    {
        // ── Configure PulseAudio sample spec ─────────────────────────────
        pa_sample_spec sampleSpec;
        sampleSpec.format   = PA_SAMPLE_S16LE;
        sampleSpec.rate     = DEFAULT_SAMPLE_RATE;
        sampleSpec.channels = static_cast<uint8_t>(DEFAULT_CHANNELS);

        // ── Buffer attributes for low-latency capture ────────────────────
        // fragsize = bytes per read (10ms frame)
        // Other fields set to -1 for server defaults
        const uint32_t samplesPerFrame = (DEFAULT_SAMPLE_RATE * DEFAULT_FRAME_MS) / 1000;
        const uint32_t bytesPerFrame   = samplesPerFrame * DEFAULT_CHANNELS * sizeof(int16_t);

        pa_buffer_attr bufferAttr;
        std::memset(&bufferAttr, 0xFF, sizeof(bufferAttr)); // -1 = server default
        bufferAttr.fragsize = bytesPerFrame;

        // ── Determine source name ────────────────────────────────────────
        // If no source name is set, pass nullptr to let PulseAudio pick
        // the default monitor source. For explicit loopback, the user
        // should set the monitor source name (e.g. via SetSourceName).
        const char* sourceName = m_sourceName.empty() ? nullptr : m_sourceName.c_str();

        // ── Open PulseAudio connection ───────────────────────────────────
        int paError = 0;
        pa_simple* paHandle = pa_simple_new(
            nullptr,                    // Server (nullptr = default)
            "NimbusStream",             // Application name
            PA_STREAM_RECORD,           // Direction: capture
            sourceName,                 // Source (nullptr = default monitor)
            "Audio Capture",            // Stream description
            &sampleSpec,                // Sample format
            nullptr,                    // Channel map (nullptr = default)
            &bufferAttr,                // Buffer attributes
            &paError                    // Error code output
        );

        if (paHandle == nullptr)
        {
            NLog::Error(LOG_TAG, "Failed to open PulseAudio: %s (error %d)",
                        pa_strerror(paError), paError);
            m_running.store(false, std::memory_order_relaxed);
            return;
        }

        NLog::Info(LOG_TAG, "PulseAudio capture started: %u Hz, %u ch, S16LE, "
                   "frame=%u ms (%u samples, %u bytes)",
                   DEFAULT_SAMPLE_RATE, DEFAULT_CHANNELS,
                   DEFAULT_FRAME_MS, samplesPerFrame, bytesPerFrame);

        m_running.store(true, std::memory_order_relaxed);

        // ── Capture loop ─────────────────────────────────────────────────
        std::vector<int16_t> frameBuffer(samplesPerFrame * DEFAULT_CHANNELS);
        auto startTime = std::chrono::steady_clock::now();

        while (!m_stopRequested.load(std::memory_order_relaxed))
        {
            // pa_simple_read blocks until a full frame is available.
            // With fragsize set to 10ms, this naturally paces the loop.
            paError = 0;
            int readResult = pa_simple_read(
                paHandle,
                frameBuffer.data(),
                bytesPerFrame,
                &paError
            );

            if (readResult < 0)
            {
                NLog::Error(LOG_TAG, "PulseAudio read error: %s (error %d)",
                            pa_strerror(paError), paError);
                // On read error, try to continue — transient errors are common
                // when the audio server is reconfiguring (e.g. sink change).
                continue;
            }

            // Compute PTS in microseconds from capture start
            auto now = std::chrono::steady_clock::now();
            int64_t pts = std::chrono::duration_cast<std::chrono::microseconds>(
                now - startTime).count();

            // Deliver PCM samples to callback
            if (m_callback)
            {
                m_callback(frameBuffer.data(), samplesPerFrame,
                           DEFAULT_SAMPLE_RATE, DEFAULT_CHANNELS, pts);
            }
        }

        // ── Cleanup ──────────────────────────────────────────────────────
        pa_simple_free(paHandle);
        m_running.store(false, std::memory_order_relaxed);

        NLog::Info(LOG_TAG, "PulseAudio capture stopped");
    }

} // namespace nsdk::audio

#endif

/*
 * NimbusStream SDK — PulseAudio Capture (Linux)
 * AMD ref: AMFAudioCapture component (amf/public/include/components/AudioCapture.h)
 * Namespace: nsdk::audio
 *
 * AMD uses AMF's AudioCapture component which wraps platform audio APIs.
 * On Linux, AMF uses PulseAudio internally. We use PulseAudio's simple API
 * (pulse-simple) directly for lower latency and fewer dependencies.
 *
 * Captures desktop/game audio from PulseAudio's monitor source (loopback
 * of the default sink). All game audio goes through PulseAudio naturally —
 * no dummy modules, no fake devices. On headless VMs, PulseAudio uses its
 * built-in virtual output as the default sink; games send audio there and
 * we capture it from the .monitor source.
 *
 * Delivers interleaved float PCM at 48kHz stereo — the native format for
 * Opus encoding.
 *
 * Requires: libpulse-simple, libpulse
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifndef _WIN32

#include "transports/transport-common/Audio.h"

#include <pulse/simple.h>
#include <pulse/error.h>

#include <atomic>
#include <thread>
#include <functional>
#include <cstdint>
#include <string>
#include <vector>

namespace nsdk::audio
{
    class PulseAudioCapture
    {
    public:
        typedef std::unique_ptr<PulseAudioCapture> Ptr;

        // Callback signature: (pcmData, dataSize, pts, duration)
        using CaptureCallback = std::function<void(const uint8_t*, size_t, int64_t, int64_t)>;

    public:
        PulseAudioCapture();
        ~PulseAudioCapture();

        /// Initialize PulseAudio capture.
        /// @param sampleRate   Sample rate in Hz (48000 recommended for Opus)
        /// @param channels     Number of channels (2 = stereo)
        /// @param format       Audio format (FLT for Opus, S16 for PCM)
        /// @param callback     Called on capture thread with PCM data
        bool Init(uint32_t sampleRate, uint32_t channels, NAudioFormat format,
                  CaptureCallback callback);

        /// Stop capture thread and release PulseAudio resources.
        void Terminate();

        /// Set a secondary callback for raw PCM feed (e.g., WebRTC audio track).
        /// Called on the capture thread alongside the primary callback.
        void SetSecondaryCallback(CaptureCallback callback) { m_SecondaryCallback = std::move(callback); }

        /// Whether capture is currently running.
        bool IsCapturing() const noexcept { return m_Capturing.load(); }

        /// Get the actual sample rate reported by PulseAudio.
        uint32_t GetSampleRate() const noexcept { return m_SampleRate; }

        /// Get the actual channel count.
        uint32_t GetChannels() const noexcept { return m_Channels; }

        /// Get the capture format.
        NAudioFormat GetFormat() const noexcept { return m_Format; }

    private:
        void CaptureThread();

        pa_simple*              m_PaSimple      = nullptr;
        std::thread             m_Thread;
        std::atomic<bool>       m_StopRequested{false};
        std::atomic<bool>       m_Capturing{false};

        CaptureCallback         m_Callback;
        CaptureCallback         m_SecondaryCallback;  // For WebRTC raw PCM feed

        uint32_t                m_SampleRate    = 48000;
        uint32_t                m_Channels      = 2;
        NAudioFormat            m_Format        = NAudioFormat::FLT;

        // Capture buffer: 20ms of audio per read (matches Opus frame size)
        uint32_t                m_FrameSamples  = 960;  // 48000 * 20ms / 1000
        std::vector<uint8_t>    m_ReadBuffer;

        // PTS tracking (100ns units, matching AMD convention)
        int64_t                 m_NextPts       = 0;
    };

} // namespace nsdk::audio

#endif

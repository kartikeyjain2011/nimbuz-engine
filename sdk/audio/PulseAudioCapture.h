/*
 * NimbusStream SDK — PulseAudio Capture (Server-Side Audio Loopback)
 * AMD ref: sdk/audio/AudioInput.h (ssdk::audio::AudioInput)
 * Namespace: nsdk::audio
 *
 * Captures system audio output via PulseAudio monitor source (loopback).
 * This is the Linux equivalent of AMD's WASAPI AudioInput on Windows.
 *
 * PulseAudio monitor sources capture the mixed audio output of the
 * system, which is exactly what we need for cloud gaming — the game's
 * audio output is captured and streamed to the client.
 *
 * Capture parameters:
 *   - Sample rate: 48000 Hz (Opus native rate, avoids resampling)
 *   - Channels: 2 (stereo)
 *   - Format: S16LE (signed 16-bit little-endian, interleaved)
 *   - Buffer: 10ms frames (960 samples at 48kHz)
 *
 * Requires: libpulse-simple
 * Link: -lpulse-simple -lpulse
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#if defined(__linux__) && !defined(__ANDROID__)

#include <cstdint>
#include <functional>
#include <memory>
#include <atomic>
#include <thread>
#include <string>

namespace nsdk::audio
{
    // =========================================================================
    // PulseAudioCapture — system audio loopback capture via PulseAudio
    //
    // Usage:
    //   PulseAudioCapture capture;
    //   capture.SetCallback([](const int16_t* pcm, size_t samples,
    //                          uint32_t rate, uint32_t channels, int64_t pts) {
    //       // Feed PCM to WebRTC audio pipeline
    //       session->PushAudioPCM(pcm, samples, rate, channels, pts);
    //   });
    //   capture.Start();
    //   // ... streaming ...
    //   capture.Stop();
    //
    // Thread safety: Start/Stop are NOT reentrant. The callback is invoked
    // from the capture thread — callers must handle their own synchronization.
    // =========================================================================

    class PulseAudioCapture
    {
    public:
        /// Callback signature for delivering captured PCM samples.
        /// @param pcmData     Interleaved S16LE PCM samples
        /// @param sampleCount Number of samples per channel in this frame
        /// @param sampleRate  Sample rate in Hz (always 48000)
        /// @param channels    Number of channels (always 2)
        /// @param pts         Presentation timestamp in microseconds
        using AudioCallback = std::function<void(
            const int16_t* pcmData,
            size_t sampleCount,
            uint32_t sampleRate,
            uint32_t channels,
            int64_t pts)>;

        // Default capture parameters (Opus-native, no resampling needed)
        static constexpr uint32_t DEFAULT_SAMPLE_RATE = 48000;
        static constexpr uint32_t DEFAULT_CHANNELS    = 2;
        static constexpr uint32_t DEFAULT_FRAME_MS    = 10;  // 10ms frames → 960 samples

    public:
        PulseAudioCapture();
        ~PulseAudioCapture();

        // Non-copyable, non-movable
        PulseAudioCapture(const PulseAudioCapture&) = delete;
        PulseAudioCapture& operator=(const PulseAudioCapture&) = delete;

        /// Set the callback that receives captured PCM audio.
        /// Must be called before Start().
        void SetCallback(AudioCallback callback);

        /// Set a custom PulseAudio source name.
        /// Default: nullptr (PulseAudio picks the default monitor source).
        /// Use "alsa_output.pci-XXXX.analog-stereo.monitor" for a specific sink.
        void SetSourceName(const std::string& sourceName);

        /// Start capturing audio on a dedicated thread.
        /// Returns true if capture started successfully.
        bool Start();

        /// Stop capturing and join the capture thread.
        void Stop();

        /// Returns true if the capture thread is running.
        bool IsRunning() const { return m_running.load(std::memory_order_relaxed); }

        /// Get the sample rate (always DEFAULT_SAMPLE_RATE).
        uint32_t GetSampleRate() const { return DEFAULT_SAMPLE_RATE; }

        /// Get the channel count (always DEFAULT_CHANNELS).
        uint32_t GetChannels() const { return DEFAULT_CHANNELS; }

    private:
        void CaptureThread();

        AudioCallback       m_callback;
        std::string         m_sourceName;       // Empty = default monitor
        std::atomic<bool>   m_running{false};
        std::atomic<bool>   m_stopRequested{false};
        std::thread         m_captureThread;
    };

} // namespace nsdk::audio

#endif

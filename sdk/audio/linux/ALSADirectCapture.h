/*
 * NimbusStream SDK — ALSA Direct Capture (Linux)
 *
 * Enterprise audio capture: zero middlemen.
 * Reads PCM directly from ALSA hw device (snd-dummy or real card).
 * No PulseAudio. No PipeWire. No daemons. No sockets.
 *
 * Architecture:
 *   snd-dummy kernel module → /dev/snd/pcmC0D0c → ALSA snd_pcm_readi()
 *     → interleaved S16LE PCM → callback → OpusPassThroughSource
 *     → WebRTC built-in Opus encoder → RTP → browser
 *
 * Why not PulseAudio/PipeWire:
 *   - PipeWire refuses to run as root (ConditionUser=!root)
 *   - PulseAudio not installed on Arch gaming VMs
 *   - Extra daemon = extra failure point, extra latency, extra memory
 *   - ALSA is always available (kernel module, no userspace daemon)
 *
 * Why WebRTC's built-in Opus encoder (not our own):
 *   - WebRTC's Opus encoder handles DTX, FEC, bandwidth adaptation,
 *     and jitter buffer integration automatically
 *   - Feeding raw PCM into WebRTC's audio pipeline is the correct pattern
 *     (same as NVIDIA Omniverse, Google Stadia, Parsec)
 *   - Our OpusPassThroughSource already does this correctly
 *
 * Drop-in replacement for PulseAudioCapture — same callback interface.
 *
 * ALSA API reference: https://www.alsa-project.org/alsa-doc/alsa-lib/
 * Key functions: snd_pcm_open, snd_pcm_hw_params_*, snd_pcm_readi,
 *                snd_pcm_recover, snd_pcm_close
 *
 * Requires: libasound (ALSA lib) — always present on Linux
 *
 * Namespace: nsdk::audio
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifndef _WIN32

#include "transports/transport-common/Audio.h"

#include <alsa/asoundlib.h>

#include <atomic>
#include <thread>
#include <functional>
#include <cstdint>
#include <string>
#include <vector>

namespace nsdk::audio
{
    class ALSADirectCapture
    {
    public:
        typedef std::unique_ptr<ALSADirectCapture> Ptr;

        // Same callback signature as PulseAudioCapture for drop-in replacement
        using CaptureCallback = std::function<void(const uint8_t*, size_t, int64_t, int64_t)>;

    public:
        ALSADirectCapture();
        ~ALSADirectCapture();

        /// Initialize ALSA capture from the specified device.
        /// @param sampleRate   Sample rate in Hz (48000 for Opus)
        /// @param channels     Number of channels (2 = stereo)
        /// @param format       Audio format (FLT for float32, S16 for int16)
        /// @param callback     Called on capture thread with PCM data
        /// @param device       ALSA device name. Use "plughw:0,0" for snd-dummy
        ///                     (plughw handles automatic format conversion).
        ///                     Use "default" for system default ALSA device.
        bool Init(uint32_t sampleRate, uint32_t channels, NAudioFormat format,
                  CaptureCallback callback, const std::string& device = "plughw:0,0");

        /// Stop capture thread and release ALSA resources.
        void Terminate();

        /// Set a secondary callback for raw PCM feed (e.g., WebRTC audio track).
        void SetSecondaryCallback(CaptureCallback callback)
        {
            m_SecondaryCallback = std::move(callback);
        }

        bool IsCapturing() const noexcept { return m_Capturing.load(); }
        uint32_t GetSampleRate() const noexcept { return m_SampleRate; }
        uint32_t GetChannels() const noexcept { return m_Channels; }
        NAudioFormat GetFormat() const noexcept { return m_Format; }

    private:
        void CaptureThread();

        snd_pcm_t*              m_Handle        = nullptr;
        std::thread             m_Thread;
        std::atomic<bool>       m_StopRequested{false};
        std::atomic<bool>       m_Capturing{false};

        CaptureCallback         m_Callback;
        CaptureCallback         m_SecondaryCallback;

        uint32_t                m_SampleRate    = 48000;
        uint32_t                m_Channels      = 2;
        NAudioFormat            m_Format        = NAudioFormat::FLT;
        std::string             m_DeviceName;

        // 20ms frames at 48kHz = 960 samples per channel (matches Opus frame size)
        uint32_t                m_FrameSamples  = 960;
        size_t                  m_FrameBytes    = 0;
        std::vector<uint8_t>    m_ReadBuffer;

        // PTS tracking (100ns units, matching AMD convention)
        int64_t                 m_NextPts       = 0;
        // Duration of one 20ms frame in 100ns units
        static constexpr int64_t FRAME_DURATION_100NS = 200000; // 20ms = 200,000 * 100ns
    };

} // namespace nsdk::audio

#endif

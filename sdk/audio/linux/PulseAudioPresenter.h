/*
 * NimbusStream SDK — PulseAudio Presenter (Client Playback)
 *
 * AMD ref: amf/public/samples/CPPSamples/common/AudioPresenterLinux.h
 * Namespace: nsdk::audio
 *
 * Plays decoded PCM audio via PulseAudio simple API (pa_simple).
 * Implements AudioPresenter interface for the client-side audio pipeline.
 *
 * Uses PA_STREAM_PLAYBACK with configurable sample rate, channels, and format.
 * Supports pause/resume and flush for AV sync adjustments.
 *
 * GPU: N/A (CPU audio path)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#if defined(__linux__) && !defined(__ANDROID__)

#include "../AudioReceiverPipeline.h"

#include <pulse/simple.h>
#include <pulse/error.h>

#include <atomic>
#include <mutex>

namespace nsdk::audio
{
    class PulseAudioPresenter : public AudioPresenter
    {
    public:
        struct Config
        {
            uint32_t    sampleRate  = 48000;
            uint32_t    channels    = 2;
            pa_sample_format_t format = PA_SAMPLE_S16LE;
        };

        PulseAudioPresenter();
        explicit PulseAudioPresenter(const Config& config);
        ~PulseAudioPresenter() override;

        PulseAudioPresenter(const PulseAudioPresenter&) = delete;
        PulseAudioPresenter& operator=(const PulseAudioPresenter&) = delete;

        // AudioPresenter interface
        Result Init() override;
        Result Terminate() override;
        Result SubmitInput(const uint8_t* pcmData, size_t dataSize, int64_t pts, int64_t duration) override;
        Result Flush() override;
        Result GetDescription(int64_t& bitRate, int64_t& sampleRate, int64_t& channels,
                               int64_t& format, int64_t& layout, int64_t& blockAlign) const override;
        Result Resume() override;
        Result Pause() override;

    private:
        Config              m_Config;
        pa_simple*          m_PaStream      = nullptr;
        mutable std::recursive_mutex  m_Guard;
        std::atomic<bool>   m_Paused{false};
        std::atomic<bool>   m_Initialized{false};
    };

} // namespace nsdk::audio

#endif // __linux__ && !__ANDROID__

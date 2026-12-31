/*
 * NimbusStream SDK — Android AAudio Presenter
 * AMD ref: sdk/audio/android/AudioPresenterAndroid.h (ssdk::audio::AudioPresenterAndroid)
 * Namespace: nsdk::audio
 *
 * AMD's AudioPresenterAndroid uses Android's AAudio API for low-latency
 * audio playback. It implements the AudioPresenter interface with:
 *   - AAudioStreamBuilder for stream configuration
 *   - AAudioStream with data callback for zero-copy playback
 *   - Buffer queue with primer for initial latency compensation
 *   - Error callback for stream recovery
 *
 * NimbusStream mirrors the same AAudio pattern:
 *   - aaudio_data_callback_result_t DataCallback for audio rendering
 *   - Buffer queue with configurable primer duration
 *   - Automatic stream recovery on error
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#if defined(__ANDROID__)

#include "../AudioReceiverPipeline.h"

#include <aaudio/AAudio.h>
#include <vector>
#include <deque>
#include <mutex>
#include <atomic>
#include <cstdint>
#include <memory>

namespace nsdk::audio
{
    class AAudioPresenter : public AudioPresenter
    {
    public:
        typedef std::shared_ptr<AAudioPresenter> Ptr;

    public:
        AAudioPresenter() = default;
        ~AAudioPresenter() override;

        Result Init() override;
        Result Terminate() override;

        Result GetDescription(int64_t& bitRate, int64_t& sampleRate, int64_t& channels,
                               int64_t& format, int64_t& layout, int64_t& blockAlign) const override;

        // Configure audio parameters (call before Init or after stream change)
        Result SetSampleRate(int32_t sampleRate);
        Result SetFormat(NAudioFormat format);
        Result SetChannels(int32_t numChannels);
        Result SetLayout(int32_t layout);

        // Submit decoded PCM for playback
        Result SubmitInput(const uint8_t* pcmData, size_t dataSize, int64_t pts, int64_t duration) override;

        Result Flush() override;

        Result Resume() override;
        Result Pause() override;
        bool IsPlaying() const;

    protected:
        // AAudio callbacks
        static aaudio_data_callback_result_t DataCallback(AAudioStream* stream, void* userData,
                                                           void* audioData, int32_t numFrames);
        static void ErrorCallback(AAudioStream* stream, void* userData, aaudio_result_t error);

        // Helper methods
        int GetBytesPerSample() const;
        void Prime(int milliseconds);
        void PlayRequestedSamples(uint8_t* buf, int32_t numFrames);

    private:
        AAudioStream*               m_Stream        = nullptr;

        struct AudioConfig
        {
            aaudio_format_t         sampleFormat    = AAUDIO_FORMAT_PCM_I16;
            int32_t                 sampleRate      = 48000;
            int32_t                 channels        = 2;
            int32_t                 layout          = AudioChannelLayout::LAYOUT_STEREO;
        };

        struct BufferDescriptor
        {
            typedef std::deque<BufferDescriptor> Queue;

            std::vector<uint8_t>    data;
            size_t                  offset          = 0;
            int64_t                 pts             = 0;
            int64_t                 duration        = 0;
        };

        mutable std::recursive_mutex          m_Guard;
        mutable std::recursive_mutex          m_BufferGuard;

        BufferDescriptor::Queue     m_InputQueue;
        size_t                      m_BytesInQueue  = 0;

        AudioConfig                 m_Config;
        std::atomic<bool>           m_Initialized{false};
        std::atomic<bool>           m_Playing{false};

        // Primer: pre-buffer audio before starting playback to avoid underruns
        size_t                      m_PrimerBytesRemaining  = 0;

        int64_t                     m_PrevBufSubmissionTime = 0;
        int64_t                     m_PrevBufDuration       = 0;
        bool                        m_FirstBuffer           = true;

        int32_t                     m_BufferCapacity        = 0;
        int32_t                     m_CurrentBufferSize     = 0;
        int32_t                     m_UnderrunCount         = 0;
    };

} // namespace nsdk::audio

#endif // __ANDROID__

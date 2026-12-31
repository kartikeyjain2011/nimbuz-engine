/*
 * NimbusStream SDK — Audio Receiver Pipeline
 * AMD ref: sdk/audio/AudioReceiverPipeline.h (ssdk::audio::AudioReceiverPipeline)
 * Namespace: nsdk::audio
 *
 * AMD's AudioReceiverPipeline is the client-side audio receive pipeline:
 *   transport → AudioInput (decode) → optional converter → presenter (playback)
 *
 * It inherits from util::AVPipeline and AudioInput::Consumer.
 * OnInputChanged handles codec changes (reinitializes decoder).
 * SubmitInput feeds encoded data to AudioInput.
 * OnAudioBuffer (Consumer callback) receives decoded PCM and passes
 * it through the pipeline to the audio presenter.
 *
 * NimbusStream version:
 *   - AudioInput::Consumer delivers decoded PCM
 *   - AudioPresenter interface for platform-specific playback
 *   - Handles codec reinit on stream parameter changes
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "AudioInput.h"
#include "transports/transport-common/Transport.h"

#include <memory>
#include <mutex>
#include <vector>

namespace nsdk::audio
{
    // Abstract audio presenter interface
    // AMD: AudioPresenter (from amf/public/samples/CPPSamples/common/AudioPresenter.h)
    // Platform implementations: WASAPI (Windows), PulseAudio (Linux), AAudio (Android)
    class AudioPresenter
    {
    public:
        typedef std::shared_ptr<AudioPresenter> Ptr;
        virtual ~AudioPresenter() = default;

        virtual Result Init() = 0;
        virtual Result Terminate() = 0;

        // Submit decoded PCM for playback
        virtual Result SubmitInput(const uint8_t* pcmData, size_t dataSize, int64_t pts, int64_t duration) = 0;

        // Flush pending audio
        virtual Result Flush() = 0;

        // Get presenter's audio configuration
        virtual Result GetDescription(int64_t& bitRate, int64_t& sampleRate, int64_t& channels,
                                       int64_t& format, int64_t& layout, int64_t& blockAlign) const = 0;

        // Playback control
        virtual Result Resume() = 0;
        virtual Result Pause() = 0;
    };

    class AudioReceiverPipeline : protected AudioInput::Consumer
    {
    public:
        typedef std::shared_ptr<AudioReceiverPipeline> Ptr;

    public:
        AudioReceiverPipeline(AudioPresenter::Ptr presenter);
        ~AudioReceiverPipeline();

        Result Init();
        void Terminate();

        // Called when audio stream parameters change (new codec, sample rate, etc.)
        // AMD: AudioReceiverPipeline::OnInputChanged(codec, initID, channels, layout, samplingRate, format, initBlock)
        virtual Result OnInputChanged(const char* codec, transport_common::InitID initID,
                                       uint32_t channels, uint32_t layout, uint32_t samplingRate,
                                       NAudioFormat format, const std::vector<uint8_t>& initBlock);

        // Submit encoded audio data from transport
        virtual Result SubmitInput(const uint8_t* data, size_t dataSize, int64_t pts, int64_t duration, bool discontinuity);

    protected:
        // AudioInput::Consumer callback — receives decoded PCM
        void OnAudioBuffer(const uint8_t* pcmData, size_t dataSize,
                           int64_t pts, int64_t duration) override;

    private:
        mutable std::recursive_mutex                  m_Guard;

        AudioInput::Ptr                     m_Input;
        AudioPresenter::Ptr                 m_Presenter;

        transport_common::InitID            m_InitID    = 0;

        // Format conversion state (AMD: FFMPEGAudioConverter equivalent)
        bool                                m_NeedsSampleRateConversion = false;
        bool                                m_NeedsChannelConversion    = false;
        bool                                m_NeedsFormatConversion     = false;
        NAudioFormat                        m_DecoderFormat             = NAudioFormat::UNKNOWN;
        uint32_t                            m_DecoderChannels           = 2;
        uint32_t                            m_DecoderSamplingRate       = 48000;
        std::vector<uint8_t>                m_ConvertBuffer;
    };

} // namespace nsdk::audio

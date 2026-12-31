/*
 * NimbusStream SDK — Audio Input Pipeline (Client-Side)
 * AMD ref: sdk/audio/AudioInput.h (ssdk::audio::AudioInput)
 * Namespace: nsdk::audio
 *
 * AMD's AudioInput is the client-side audio pipeline:
 *   receive encoded audio → decode → deliver to Consumer callback
 *
 * It owns an AudioDecodeEngine, a pump thread, and an input queue.
 * The Consumer interface (OnAudioBuffer) delivers decoded PCM to the
 * audio presenter for playback.
 *
 * NimbusStream replaces:
 *   - AMF threading → std::thread
 *   - AMF buffer types → raw PCM byte buffers
 *   - amf::AMFContext → not needed
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
#endif

#include "decoders/AudioDecodeEngine.h"

#include <deque>
#include <string>
#include <memory>
#include <mutex>
#include <thread>
#include <condition_variable>
#include <atomic>
#include <vector>

namespace nsdk::audio
{
    class AudioInput
    {
    public:
        typedef std::shared_ptr<AudioInput> Ptr;

        // Consumer interface: receives decoded PCM audio
        // AMD: ssdk::audio::AudioInput::Consumer
        class Consumer
        {
        public:
            virtual ~Consumer() = default;
            virtual void OnAudioBuffer(const uint8_t* pcmData, size_t dataSize,
                                        int64_t pts, int64_t duration) = 0;
        };

        static constexpr uint32_t DEFAULT_CHANNELS      = 2;
        static constexpr uint32_t DEFAULT_SAMPLING_RATE  = 48000;

    public:
        AudioInput(Consumer& sink);

        // Initialize with codec and stream parameters
        // AMD: AudioInput::Init(codecName, format, channels, layout, samplingRate, initBlock)
        Result Init(const char* codecName, NAudioFormat format, uint32_t channels, uint32_t layout,
                    uint32_t samplingRate, const uint8_t* initBlock, size_t initBlockSize);

        Result Terminate();

        bool IsCodecSupported(const char* codecName) const;

        NAudioFormat GetOutputFormat() const noexcept;
        uint32_t GetChannels() const noexcept;
        uint32_t GetLayout() const noexcept;
        uint32_t GetSamplingRate() const noexcept;

        // Submit encoded audio data for decoding
        // AMD: AudioInput::SubmitInput(AMFBuffer*, discontinuity)
        Result SubmitInput(const uint8_t* data, size_t dataSize, int64_t pts, int64_t duration, bool discontinuity);

    private:
        static Result CreateDecoder(const char* codecName, AudioDecodeEngine::Ptr& decoder);
        void PumpThread();

        struct InputBuffer
        {
            std::vector<uint8_t>    data;
            int64_t                 pts             = 0;
            int64_t                 duration        = 0;
            bool                    discontinuity   = false;
        };

        mutable std::recursive_mutex              m_Guard;
        Consumer&                       m_Sink;
        AudioDecodeEngine::Ptr          m_Decoder;

        NAudioFormat                    m_Format        = NAudioFormat::UNKNOWN;
        uint32_t                        m_Channels      = DEFAULT_CHANNELS;
        uint32_t                        m_Layout        = AudioChannelLayout::LAYOUT_STEREO;
        uint32_t                        m_SamplingRate  = DEFAULT_SAMPLING_RATE;

        // Input queue + pump thread
        std::recursive_mutex                      m_InputMutex;
        std::deque<InputBuffer>         m_InputQueue;
        std::condition_variable_any         m_InputCV;
        std::thread                     m_PumpThreadObj;
        std::atomic<bool>               m_StopRequested{false};

        static constexpr size_t         MAX_INPUT_QUEUE_DEPTH = 30;
    };

} // namespace nsdk::audio

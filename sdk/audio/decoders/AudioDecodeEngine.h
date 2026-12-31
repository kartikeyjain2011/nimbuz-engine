/*
 * NimbusStream SDK — Abstract Audio Decode Engine
 * AMD ref: sdk/audio/decoders/AudioDecodeEngine.h (ssdk::audio::AudioDecodeEngine)
 * Namespace: nsdk::audio
 *
 * AMD's AudioDecodeEngine is an abstract base for all audio decoders.
 * It stores format, channels, layout, samplingRate and provides
 * virtual Init/Terminate/SubmitInput/QueryOutput/Flush/Drain.
 *
 * Our version replaces AMF types:
 *   - amf::AMF_AUDIO_FORMAT → nsdk::NAudioFormat
 *   - amf::AMFBuffer* → raw uint8_t* encoded data
 *   - amf::AMFAudioBuffer* → decoded PCM output via vector
 *   - AMF_RESULT → nsdk::audio::Result
 *
 * Concrete implementations: OpusDecoder, AACDecoder, PCMDecoder
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "../AudioCodecs.h"
#include "transports/transport-common/Audio.h"

#include <cstdint>
#include <memory>
#include <vector>
#include <mutex>

namespace nsdk::audio
{
    // Result enum is defined in AudioCodecs.h (included above)

    class AudioDecodeEngine
    {
    public:
        typedef std::shared_ptr<AudioDecodeEngine> Ptr;

    protected:
        AudioDecodeEngine() = default;

    private:
        AudioDecodeEngine(const AudioDecodeEngine&) = delete;
        AudioDecodeEngine& operator=(const AudioDecodeEngine&) = delete;

    public:
        virtual ~AudioDecodeEngine() = default;

        // Initialize decoder with stream parameters and optional init block (extradata)
        // AMD: AudioDecodeEngine::Init(format, channels, layout, samplingRate, initBlock)
        virtual Result Init(NAudioFormat format, int32_t channels, int32_t layout,
                            int32_t samplingRate, const uint8_t* initBlock, size_t initBlockSize);

        virtual void Terminate() = 0;

        // Submit encoded audio data for decoding
        virtual Result SubmitInput(const uint8_t* data, size_t dataSize, int64_t pts, int64_t duration) = 0;

        // Retrieve decoded PCM output
        // outputData: receives interleaved PCM samples
        // pts/duration: output timestamps
        virtual Result QueryOutput(std::vector<uint8_t>& outputData, int64_t& pts, int64_t& duration) = 0;

        virtual Result Flush() = 0;
        virtual Result Drain() = 0;

        // Codec identification
        virtual const char* GetCodecName() const noexcept = 0;

        // Accessors
        inline NAudioFormat GetFormat() const noexcept { return m_Format; }
        inline int32_t GetChannels() const noexcept { return m_Channels; }
        inline int32_t GetLayout() const noexcept { return m_Layout; }
        inline int32_t GetSamplingRate() const noexcept { return m_SamplingRate; }

    protected:
        NAudioFormat    m_Format        = NAudioFormat::UNKNOWN;
        int32_t         m_Channels      = 2;
        int32_t         m_Layout        = AudioChannelLayout::LAYOUT_STEREO;
        int32_t         m_SamplingRate  = 48000;
    };

} // namespace nsdk::audio

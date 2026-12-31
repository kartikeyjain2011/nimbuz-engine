/*
 * NimbusStream SDK - Abstract Audio Encode Engine
 * AMD ref: sdk/audio/encoders/AudioEncodeEngine.h (ssdk::audio::AudioEncodeEngine)
 * Namespace: nsdk::audio
 *
 * AMD's AudioEncodeEngine is an abstract base for all audio encoders.
 * It stores channels, layout, samplingRate, bitrate, format and provides
 * virtual Init/Terminate/SubmitInput/QueryOutput/Flush/Drain/GetExtraData.
 *
 * Our version replaces AMF types:
 *   - amf::AMF_AUDIO_FORMAT -> nsdk::NAudioFormat
 *   - amf::AMFAudioBuffer* -> const float* / const int16_t* raw PCM buffers
 *   - amf::AMFBuffer* -> NBufferPtr (shared_ptr<NBuffer>)
 *   - AMF_RESULT -> nsdk::audio::Result enum
 *
 * Concrete implementations: OpusEncoder, AACEncoder, PCMEncoder
 *
 * MIT License - Copyright (c) 2025 NimbusPlay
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
    // Result enum is defined in AudioCodecs.h (shared by encode + decode engines)

    class AudioEncodeEngine
    {
    public:
        typedef std::shared_ptr<AudioEncodeEngine> Ptr;

    protected:
        AudioEncodeEngine() = default;

    private:
        AudioEncodeEngine(const AudioEncodeEngine&) = delete;
        AudioEncodeEngine& operator=(const AudioEncodeEngine&) = delete;

    public:
        virtual ~AudioEncodeEngine() = default;

        // Initialize encoder with output parameters
        // AMD: AudioEncodeEngine::Init(channels, layout, samplingRate, bitrate)
        virtual Result Init(int32_t channels, int32_t layout, int32_t samplingRate, int32_t bitrate);

        virtual void Terminate() = 0;

        // Submit raw PCM audio for encoding
        // data: interleaved PCM samples (float or int16 depending on GetFormat())
        // sampleCount: number of samples per channel in this buffer
        // pts: presentation timestamp in 100ns units
        // duration: buffer duration in 100ns units
        virtual Result SubmitInput(const uint8_t* data, size_t dataSize, int64_t pts, int64_t duration) = 0;

        // Retrieve encoded output packet
        // outputData: receives encoded bytes
        // pts/duration: output timestamps
        // Returns OK if packet available, NEED_MORE_INPUT if encoder needs more data
        virtual Result QueryOutput(std::vector<uint8_t>& outputData, int64_t& pts, int64_t& duration) = 0;

        virtual Result Flush() = 0;
        virtual Result Drain() = 0;

        // Get codec-specific init/extradata block (e.g. Opus header, AAC AudioSpecificConfig)
        virtual Result GetExtraData(std::vector<uint8_t>& extraData) const = 0;

        // Codec identification
        virtual const char* GetCodecName() const noexcept = 0;
        virtual const char* GetCodecID() const noexcept = 0;

        // Accessors for current encoder state
        inline NAudioFormat GetFormat() const noexcept { return m_Format; }
        inline int32_t GetChannels() const noexcept { return m_Channels; }
        inline int32_t GetLayout() const noexcept { return m_Layout; }
        inline int32_t GetSamplingRate() const noexcept { return m_SamplingRate; }
        inline int32_t GetBitrate() const noexcept { return m_Bitrate; }

        // Dynamic bitrate update (AMD: AudioEncodeEngine::UpdateBitrate)
        virtual Result UpdateBitrate(int32_t bitrate);

    protected:
        NAudioFormat    m_Format        = NAudioFormat::UNKNOWN;
        int32_t         m_Channels      = 2;
        int32_t         m_Layout        = AudioChannelLayout::LAYOUT_STEREO;
        int32_t         m_SamplingRate  = 48000;
        int32_t         m_Bitrate       = 0;
    };

} // namespace nsdk::audio

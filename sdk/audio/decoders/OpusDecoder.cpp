/*
 * NimbusStream SDK — Opus Audio Decoder (Implementation)
 * AMD ref: sdk/audio/decoders/AMFAudioDecoder.cpp + AudioDecoderOPUS.cpp
 * Namespace: nsdk::audio
 *
 * Uses libopus directly:
 *   - opus_decoder_create(sampleRate, channels, &error)
 *   - opus_decode_float(decoder, data, len, pcmOut, frameSamples, fec)
 *   - opus_decode(decoder, data, len, pcmOut, frameSamples, fec) for S16
 *   - PLC: opus_decode_float(decoder, nullptr, 0, pcmOut, frameSamples, 0)
 *   - FEC: decode previous packet's FEC data when current packet arrives
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "OpusDecoder.h"
#include <cstring>
#include <algorithm>

namespace nsdk::audio
{
    OpusDecoder::OpusDecoder()
    {
        m_Format = NAudioFormat::FLT;
    }

    OpusDecoder::~OpusDecoder()
    {
        Terminate();
    }

    Result OpusDecoder::Init(NAudioFormat format, int32_t channels, int32_t layout,
                              int32_t samplingRate, const uint8_t* initBlock, size_t initBlockSize)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_Initialized)
        {
            // Internal cleanup without re-locking
            if (m_Decoder != nullptr)
            {
                opus_decoder_destroy(m_Decoder);
                m_Decoder = nullptr;
            }
            m_OutputQueue.clear();
            m_PrevPacket.clear();
            m_Initialized = false;
        }

        // Opus supports 8000, 12000, 16000, 24000, 48000 Hz
        if (samplingRate != 8000 && samplingRate != 12000 &&
            samplingRate != 16000 && samplingRate != 24000 && samplingRate != 48000)
        {
            return Result::INVALID_ARG;
        }

        if (channels < 1 || channels > 2)
        {
            return Result::INVALID_ARG;
        }

        Result baseResult = AudioDecodeEngine::Init(format, channels, layout, samplingRate, initBlock, initBlockSize);
        if (baseResult != Result::OK)
        {
            return baseResult;
        }

        int opusError = 0;
        m_Decoder = opus_decoder_create(samplingRate, channels, &opusError);
        if (opusError != OPUS_OK || m_Decoder == nullptr)
        {
            m_Decoder = nullptr;
            return Result::FAIL;
        }

        // Calculate frame size: 20ms at the given sample rate
        m_FrameSamples = samplingRate * DEFAULT_FRAME_SIZE_MS / 1000;

        m_OutputQueue.clear();
        m_PrevPacket.clear();
        m_Initialized = true;

        return Result::OK;
    }

    void OpusDecoder::Terminate()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (m_Decoder != nullptr)
        {
            opus_decoder_destroy(m_Decoder);
            m_Decoder = nullptr;
        }
        m_OutputQueue.clear();
        m_PrevPacket.clear();
        m_Initialized = false;
    }

    Result OpusDecoder::SubmitInput(const uint8_t* data, size_t dataSize, int64_t pts, int64_t duration)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (!m_Initialized || m_Decoder == nullptr)
        {
            return Result::NOT_INITIALIZED;
        }

        int decodedSamples = 0;

        if (m_Format == NAudioFormat::FLT || m_Format == NAudioFormat::FLTP)
        {
            // Decode to float
            std::vector<float> pcmOut(static_cast<size_t>(m_FrameSamples) * m_Channels);

            // If we have a previous packet and FEC is enabled, first try FEC decode
            // (This recovers data from the FEC embedded in the current packet for the previous frame)
            // In practice, FEC recovery happens when we detect a gap. For normal flow,
            // we just decode the current packet normally.

            decodedSamples = opus_decode_float(m_Decoder,
                                                data, static_cast<opus_int32>(dataSize),
                                                pcmOut.data(), m_FrameSamples, 0);

            if (decodedSamples > 0)
            {
                DecodedFrame frame;
                frame.data.resize(static_cast<size_t>(decodedSamples) * m_Channels * sizeof(float));
                std::memcpy(frame.data.data(), pcmOut.data(), frame.data.size());
                frame.pts = pts;
                frame.duration = (duration > 0) ? duration :
                    (static_cast<int64_t>(decodedSamples) * 10000000LL / m_SamplingRate);
                m_OutputQueue.push_back(std::move(frame));
            }
        }
        else
        {
            // Decode to S16
            std::vector<int16_t> pcmOut(static_cast<size_t>(m_FrameSamples) * m_Channels);

            decodedSamples = opus_decode(m_Decoder,
                                          data, static_cast<opus_int32>(dataSize),
                                          pcmOut.data(), m_FrameSamples, 0);

            if (decodedSamples > 0)
            {
                DecodedFrame frame;
                frame.data.resize(static_cast<size_t>(decodedSamples) * m_Channels * sizeof(int16_t));
                std::memcpy(frame.data.data(), pcmOut.data(), frame.data.size());
                frame.pts = pts;
                frame.duration = (duration > 0) ? duration :
                    (static_cast<int64_t>(decodedSamples) * 10000000LL / m_SamplingRate);
                m_OutputQueue.push_back(std::move(frame));
            }
        }

        // Store current packet for potential FEC recovery on next call
        if (data != nullptr && dataSize > 0)
        {
            m_PrevPacket.assign(data, data + dataSize);
        }

        if (decodedSamples < 0)
        {
            return Result::FAIL;
        }

        return Result::OK;
    }

    Result OpusDecoder::QueryOutput(std::vector<uint8_t>& outputData, int64_t& pts, int64_t& duration)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_OutputQueue.empty())
        {
            return Result::NEED_MORE_INPUT;
        }

        DecodedFrame& front = m_OutputQueue.front();
        outputData = std::move(front.data);
        pts = front.pts;
        duration = front.duration;
        m_OutputQueue.pop_front();

        return Result::OK;
    }

    Result OpusDecoder::Flush()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_Decoder != nullptr)
        {
            opus_decoder_ctl(m_Decoder, OPUS_RESET_STATE);
        }
        m_OutputQueue.clear();
        m_PrevPacket.clear();

        return Result::OK;
    }

    Result OpusDecoder::Drain()
    {
        return Flush();
    }

    const char* OpusDecoder::GetCodecName() const noexcept
    {
        return CODEC_OPUS;
    }

    Result OpusDecoder::GeneratePLC(int64_t pts, int64_t duration)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (!m_Initialized || m_Decoder == nullptr)
        {
            return Result::NOT_INITIALIZED;
        }

        int decodedSamples = 0;

        if (m_Format == NAudioFormat::FLT || m_Format == NAudioFormat::FLTP)
        {
            std::vector<float> pcmOut(static_cast<size_t>(m_FrameSamples) * m_Channels);

            if (m_UseFEC && !m_PrevPacket.empty())
            {
                // Try FEC recovery using the previous packet's embedded FEC data
                decodedSamples = opus_decode_float(m_Decoder,
                                                    m_PrevPacket.data(),
                                                    static_cast<opus_int32>(m_PrevPacket.size()),
                                                    pcmOut.data(), m_FrameSamples, 1);
            }

            if (decodedSamples <= 0)
            {
                // Fall back to PLC (packet loss concealment)
                decodedSamples = opus_decode_float(m_Decoder, nullptr, 0,
                                                    pcmOut.data(), m_FrameSamples, 0);
            }

            if (decodedSamples > 0)
            {
                DecodedFrame frame;
                frame.data.resize(static_cast<size_t>(decodedSamples) * m_Channels * sizeof(float));
                std::memcpy(frame.data.data(), pcmOut.data(), frame.data.size());
                frame.pts = pts;
                frame.duration = (duration > 0) ? duration :
                    (static_cast<int64_t>(decodedSamples) * 10000000LL / m_SamplingRate);
                m_OutputQueue.push_back(std::move(frame));
            }
        }
        else
        {
            std::vector<int16_t> pcmOut(static_cast<size_t>(m_FrameSamples) * m_Channels);

            if (m_UseFEC && !m_PrevPacket.empty())
            {
                decodedSamples = opus_decode(m_Decoder,
                                              m_PrevPacket.data(),
                                              static_cast<opus_int32>(m_PrevPacket.size()),
                                              pcmOut.data(), m_FrameSamples, 1);
            }

            if (decodedSamples <= 0)
            {
                decodedSamples = opus_decode(m_Decoder, nullptr, 0,
                                              pcmOut.data(), m_FrameSamples, 0);
            }

            if (decodedSamples > 0)
            {
                DecodedFrame frame;
                frame.data.resize(static_cast<size_t>(decodedSamples) * m_Channels * sizeof(int16_t));
                std::memcpy(frame.data.data(), pcmOut.data(), frame.data.size());
                frame.pts = pts;
                frame.duration = (duration > 0) ? duration :
                    (static_cast<int64_t>(decodedSamples) * 10000000LL / m_SamplingRate);
                m_OutputQueue.push_back(std::move(frame));
            }
        }

        m_PrevPacket.clear();

        return (decodedSamples > 0) ? Result::OK : Result::FAIL;
    }

} // namespace nsdk::audio

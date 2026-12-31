/*
 * NimbusStream SDK — PCM Audio Decoder (Passthrough Implementation)
 * AMD ref: sdk/audio/decoders/AudioDecoderPCM.cpp (ssdk::audio::AudioDecoderPCM)
 * Namespace: nsdk::audio
 *
 * Passthrough decoder: queues raw PCM buffers and returns them unmodified.
 * AMD pattern: Drain() sets m_Draining flag, SubmitInput rejects new data
 * during drain, QueryOutput returns EOF_REACHED when queue empties.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "PCMDecoder.h"
#include <cstring>

namespace nsdk::audio
{
    PCMDecoder::PCMDecoder()
    {
        m_Format = NAudioFormat::S16;
    }

    PCMDecoder::~PCMDecoder()
    {
        Terminate();
    }

    Result PCMDecoder::Init(NAudioFormat format, int32_t channels, int32_t layout,
                             int32_t samplingRate, const uint8_t* initBlock, size_t initBlockSize)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_Initialized)
        {
            return Result::FAIL;    // Already initialized, call Terminate() first
        }

        Result baseResult = AudioDecodeEngine::Init(format, channels, layout, samplingRate, initBlock, initBlockSize);
        if (baseResult != Result::OK)
        {
            return baseResult;
        }

        m_Queue.clear();
        m_Draining = false;
        m_Initialized = true;

        return Result::OK;
    }

    void PCMDecoder::Terminate()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Queue.clear();
        m_Draining = false;
        m_Initialized = false;
    }

    Result PCMDecoder::SubmitInput(const uint8_t* data, size_t dataSize, int64_t pts, int64_t duration)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (!m_Initialized)
        {
            return Result::NOT_INITIALIZED;
        }
        if (m_Draining)
        {
            return Result::FAIL;    // AMD returns AMF_WRONG_STATE during drain
        }
        if (data == nullptr || dataSize == 0)
        {
            return Result::INVALID_ARG;
        }

        PCMFrame frame;
        frame.data.assign(data, data + dataSize);
        frame.pts = pts;
        frame.duration = duration;
        m_Queue.push_back(std::move(frame));

        return Result::OK;
    }

    Result PCMDecoder::QueryOutput(std::vector<uint8_t>& outputData, int64_t& pts, int64_t& duration)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (!m_Initialized)
        {
            return Result::NOT_INITIALIZED;
        }

        if (!m_Queue.empty())
        {
            PCMFrame& front = m_Queue.front();
            outputData = std::move(front.data);
            pts = front.pts;
            duration = front.duration;
            m_Queue.pop_front();
            return Result::OK;
        }

        // Queue is empty
        if (m_Draining)
        {
            m_Draining = false;
            return Result::EOF_REACHED;
        }

        return Result::NEED_MORE_INPUT;
    }

    Result PCMDecoder::Flush()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Queue.clear();
        return Result::OK;
    }

    Result PCMDecoder::Drain()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Draining = true;
        return Result::OK;
    }

    const char* PCMDecoder::GetCodecName() const noexcept
    {
        return CODEC_PCM;
    }

} // namespace nsdk::audio

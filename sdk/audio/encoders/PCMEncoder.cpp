/*
 * NimbusStream SDK — PCM Audio Encoder (Passthrough Implementation)
 * AMD ref: sdk/audio/encoders/AudioEncoderPCM.cpp (ssdk::audio::AudioEncoderPCM)
 * Namespace: nsdk::audio
 *
 * Passthrough encoder: queues raw S16 PCM buffers without compression.
 * AMD pattern: Drain() sets m_Draining flag, SubmitInput rejects new data
 * during drain, QueryOutput returns EOF_REACHED when queue empties.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "PCMEncoder.h"
#include <cstring>

namespace nsdk::audio
{
    PCMEncoder::PCMEncoder()
    {
        m_Format = NAudioFormat::S16;
    }

    PCMEncoder::~PCMEncoder()
    {
        Terminate();
    }

    Result PCMEncoder::Init(int32_t channels, int32_t layout, int32_t samplingRate, int32_t bitrate)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_Initialized)
        {
            return Result::FAIL;    // Already initialized, call Terminate() first
        }

        Result baseResult = AudioEncodeEngine::Init(channels, layout, samplingRate, bitrate);
        if (baseResult != Result::OK)
        {
            return baseResult;
        }

        m_Queue.clear();
        m_Draining = false;
        m_Initialized = true;
        m_Format = NAudioFormat::S16;

        return Result::OK;
    }

    void PCMEncoder::Terminate()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Queue.clear();
        m_Draining = false;
        m_Initialized = false;
    }

    Result PCMEncoder::SubmitInput(const uint8_t* data, size_t dataSize, int64_t pts, int64_t duration)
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

        PCMPacket pkt;
        pkt.data.assign(data, data + dataSize);
        pkt.pts = pts;
        pkt.duration = duration;
        m_Queue.push_back(std::move(pkt));

        return Result::OK;
    }

    Result PCMEncoder::QueryOutput(std::vector<uint8_t>& outputData, int64_t& pts, int64_t& duration)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (!m_Initialized)
        {
            return Result::NOT_INITIALIZED;
        }

        if (!m_Queue.empty())
        {
            PCMPacket& front = m_Queue.front();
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

    Result PCMEncoder::Flush()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Queue.clear();
        return Result::OK;
    }

    Result PCMEncoder::Drain()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Draining = true;
        return Result::OK;
    }

    Result PCMEncoder::GetExtraData(std::vector<uint8_t>& extraData) const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        extraData.clear();
        return Result::OK;
    }

    const char* PCMEncoder::GetCodecName() const noexcept
    {
        return CODEC_PCM;
    }

    const char* PCMEncoder::GetCodecID() const noexcept
    {
        return CODEC_ID_PCM;
    }

} // namespace nsdk::audio

/*
 * NimbusStream SDK — AAC Audio Encoder (Implementation)
 * AMD ref: sdk/audio/encoders/AMFAudioEncoder.cpp + AudioEncoderAAC.cpp
 * Namespace: nsdk::audio
 *
 * Uses FDK-AAC (Fraunhofer) directly:
 *   - aacEncOpen(&handle, 0, channels)
 *   - aacEncoder_SetParam: AOT=2 (AAC-LC), SAMPLERATE, CHANNELMODE, BITRATE, TRANSMUX
 *   - aacEncEncode(handle, &inBufDesc, &outBufDesc, &inArgs, &outArgs)
 *   - aacEncInfo(handle, &info) for AudioSpecificConfig
 *
 * Input: S16 interleaved PCM (FDK-AAC native format)
 * Output: AAC-LC raw frames
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "AACEncoder.h"
#include <cstring>
#include <algorithm>

namespace nsdk::audio
{
    AACEncoder::AACEncoder()
    {
        m_Format = NAudioFormat::S16;   // FDK-AAC expects S16 input
    }

    AACEncoder::~AACEncoder()
    {
        Terminate();
    }

    Result AACEncoder::Init(int32_t channels, int32_t layout, int32_t samplingRate, int32_t bitrate)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_Initialized)
        {
            // Internal cleanup without re-locking
            if (m_AACEncoder != nullptr)
            {
                aacEncClose(&m_AACEncoder);
                m_AACEncoder = nullptr;
            }
            m_AccumBuffer.clear();
            m_AccumSamples = 0;
            m_OutputQueue.clear();
            m_ASC.clear();
            m_Initialized = false;
        }

        Result baseResult = AudioEncodeEngine::Init(channels, layout, samplingRate, bitrate);
        if (baseResult != Result::OK)
        {
            return baseResult;
        }

        // Open FDK-AAC encoder
        AACENC_ERROR err = aacEncOpen(&m_AACEncoder, 0, channels);
        if (err != AACENC_OK || m_AACEncoder == nullptr)
        {
            m_AACEncoder = nullptr;
            return Result::FAIL;
        }

        // Set Audio Object Type: AAC-LC (2)
        err = aacEncoder_SetParam(m_AACEncoder, AACENC_AOT, 2);
        if (err != AACENC_OK) { aacEncClose(&m_AACEncoder); m_AACEncoder = nullptr; return Result::FAIL; }

        // Set sample rate
        err = aacEncoder_SetParam(m_AACEncoder, AACENC_SAMPLERATE, static_cast<UINT>(samplingRate));
        if (err != AACENC_OK) { aacEncClose(&m_AACEncoder); m_AACEncoder = nullptr; return Result::FAIL; }

        // Set channel mode
        CHANNEL_MODE chMode = (channels == 1) ? MODE_1 : MODE_2;
        err = aacEncoder_SetParam(m_AACEncoder, AACENC_CHANNELMODE, chMode);
        if (err != AACENC_OK) { aacEncClose(&m_AACEncoder); m_AACEncoder = nullptr; return Result::FAIL; }

        // Set bitrate
        err = aacEncoder_SetParam(m_AACEncoder, AACENC_BITRATE, static_cast<UINT>(bitrate));
        if (err != AACENC_OK) { aacEncClose(&m_AACEncoder); m_AACEncoder = nullptr; return Result::FAIL; }

        // Set transport type: raw AAC frames (no ADTS/LATM container)
        err = aacEncoder_SetParam(m_AACEncoder, AACENC_TRANSMUX, TT_MP4_RAW);
        if (err != AACENC_OK) { aacEncClose(&m_AACEncoder); m_AACEncoder = nullptr; return Result::FAIL; }

        // Initialize the encoder
        err = aacEncEncode(m_AACEncoder, nullptr, nullptr, nullptr, nullptr);
        if (err != AACENC_OK) { aacEncClose(&m_AACEncoder); m_AACEncoder = nullptr; return Result::FAIL; }

        // Get encoder info (frame size, AudioSpecificConfig)
        AACENC_InfoStruct info = {};
        err = aacEncInfo(m_AACEncoder, &info);
        if (err != AACENC_OK) { aacEncClose(&m_AACEncoder); m_AACEncoder = nullptr; return Result::FAIL; }

        m_FrameSamples = static_cast<int32_t>(info.frameLength);

        // Store AudioSpecificConfig as extradata
        if (info.confSize > 0)
        {
            m_ASC.assign(info.confBuf, info.confBuf + info.confSize);
        }

        // Allocate accumulation buffer: frameSamples * channels interleaved S16
        m_AccumBuffer.resize(static_cast<size_t>(m_FrameSamples) * channels, 0);
        m_AccumSamples = 0;
        m_AccumPts = 0;

        m_OutputQueue.clear();
        m_Initialized = true;
        m_Format = NAudioFormat::S16;

        return Result::OK;
    }

    void AACEncoder::Terminate()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (m_AACEncoder != nullptr)
        {
            aacEncClose(&m_AACEncoder);
            m_AACEncoder = nullptr;
        }
        m_AccumBuffer.clear();
        m_AccumSamples = 0;
        m_OutputQueue.clear();
        m_ASC.clear();
        m_Initialized = false;
    }

    Result AACEncoder::SubmitInput(const uint8_t* data, size_t dataSize, int64_t pts, int64_t duration)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (!m_Initialized || m_AACEncoder == nullptr)
        {
            return Result::NOT_INITIALIZED;
        }
        if (data == nullptr || dataSize == 0)
        {
            return Result::INVALID_ARG;
        }

        const int16_t* samples = reinterpret_cast<const int16_t*>(data);
        size_t totalSamples = dataSize / sizeof(int16_t);
        size_t frameTotalSamples = static_cast<size_t>(m_FrameSamples) * m_Channels;
        size_t offset = 0;

        if (m_AccumSamples == 0)
        {
            m_AccumPts = pts;
        }

        while (offset < totalSamples)
        {
            size_t spaceLeft = frameTotalSamples - m_AccumSamples;
            size_t toCopy = std::min(spaceLeft, totalSamples - offset);
            std::memcpy(m_AccumBuffer.data() + m_AccumSamples, samples + offset, toCopy * sizeof(int16_t));
            m_AccumSamples += toCopy;
            offset += toCopy;

            if (m_AccumSamples >= frameTotalSamples)
            {
                // Encode one AAC frame
                AACENC_BufDesc inBufDesc = {};
                AACENC_BufDesc outBufDesc = {};
                AACENC_InArgs inArgs = {};
                AACENC_OutArgs outArgs = {};

                // Input buffer descriptor
                void* inBuf = m_AccumBuffer.data();
                INT inBufId = IN_AUDIO_DATA;
                INT inBufSize = static_cast<INT>(frameTotalSamples * sizeof(int16_t));
                INT inBufElSize = static_cast<INT>(sizeof(int16_t));

                inBufDesc.numBufs = 1;
                inBufDesc.bufs = &inBuf;
                inBufDesc.bufferIdentifiers = &inBufId;
                inBufDesc.bufSizes = &inBufSize;
                inBufDesc.bufElSizes = &inBufElSize;

                inArgs.numInSamples = static_cast<INT>(frameTotalSamples);

                // Output buffer
                std::vector<uint8_t> outData(8192);
                void* outBuf = outData.data();
                INT outBufId = OUT_BITSTREAM_DATA;
                INT outBufSize = static_cast<INT>(outData.size());
                INT outBufElSize = 1;

                outBufDesc.numBufs = 1;
                outBufDesc.bufs = &outBuf;
                outBufDesc.bufferIdentifiers = &outBufId;
                outBufDesc.bufSizes = &outBufSize;
                outBufDesc.bufElSizes = &outBufElSize;

                AACENC_ERROR err = aacEncEncode(m_AACEncoder, &inBufDesc, &outBufDesc, &inArgs, &outArgs);
                if (err == AACENC_OK && outArgs.numOutBytes > 0)
                {
                    int64_t frameDuration = static_cast<int64_t>(m_FrameSamples) * 10000000LL / m_SamplingRate;

                    EncodedPacket ep;
                    ep.data.assign(outData.data(), outData.data() + outArgs.numOutBytes);
                    ep.pts = m_AccumPts;
                    ep.duration = frameDuration;
                    m_OutputQueue.push_back(std::move(ep));

                    m_AccumPts += frameDuration;
                }

                m_AccumSamples = 0;
            }
        }

        return Result::OK;
    }

    Result AACEncoder::QueryOutput(std::vector<uint8_t>& outputData, int64_t& pts, int64_t& duration)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_OutputQueue.empty())
        {
            return Result::NEED_MORE_INPUT;
        }

        EncodedPacket& front = m_OutputQueue.front();
        outputData = std::move(front.data);
        pts = front.pts;
        duration = front.duration;
        m_OutputQueue.pop_front();

        return Result::OK;
    }

    Result AACEncoder::Flush()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (!m_Initialized)
        {
            return Result::NOT_INITIALIZED;
        }

        // Flush partial frame with silence padding
        if (m_AccumSamples > 0)
        {
            size_t frameTotalSamples = static_cast<size_t>(m_FrameSamples) * m_Channels;
            std::memset(m_AccumBuffer.data() + m_AccumSamples, 0,
                        (frameTotalSamples - m_AccumSamples) * sizeof(int16_t));

            AACENC_BufDesc inBufDesc = {};
            AACENC_BufDesc outBufDesc = {};
            AACENC_InArgs inArgs = {};
            AACENC_OutArgs outArgs = {};

            void* inBuf = m_AccumBuffer.data();
            INT inBufId = IN_AUDIO_DATA;
            INT inBufSize = static_cast<INT>(frameTotalSamples * sizeof(int16_t));
            INT inBufElSize = static_cast<INT>(sizeof(int16_t));

            inBufDesc.numBufs = 1;
            inBufDesc.bufs = &inBuf;
            inBufDesc.bufferIdentifiers = &inBufId;
            inBufDesc.bufSizes = &inBufSize;
            inBufDesc.bufElSizes = &inBufElSize;
            inArgs.numInSamples = static_cast<INT>(frameTotalSamples);

            std::vector<uint8_t> outData(8192);
            void* outBuf = outData.data();
            INT outBufId = OUT_BITSTREAM_DATA;
            INT outBufSize = static_cast<INT>(outData.size());
            INT outBufElSize = 1;

            outBufDesc.numBufs = 1;
            outBufDesc.bufs = &outBuf;
            outBufDesc.bufferIdentifiers = &outBufId;
            outBufDesc.bufSizes = &outBufSize;
            outBufDesc.bufElSizes = &outBufElSize;

            AACENC_ERROR err = aacEncEncode(m_AACEncoder, &inBufDesc, &outBufDesc, &inArgs, &outArgs);
            if (err == AACENC_OK && outArgs.numOutBytes > 0)
            {
                int64_t frameDuration = static_cast<int64_t>(m_FrameSamples) * 10000000LL / m_SamplingRate;
                EncodedPacket ep;
                ep.data.assign(outData.data(), outData.data() + outArgs.numOutBytes);
                ep.pts = m_AccumPts;
                ep.duration = frameDuration;
                m_OutputQueue.push_back(std::move(ep));
            }

            m_AccumSamples = 0;
        }

        return Result::OK;
    }

    Result AACEncoder::Drain()
    {
        return Flush();
    }

    Result AACEncoder::GetExtraData(std::vector<uint8_t>& extraData) const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        extraData = m_ASC;
        return Result::OK;
    }

    const char* AACEncoder::GetCodecName() const noexcept
    {
        return CODEC_AAC;
    }

    const char* AACEncoder::GetCodecID() const noexcept
    {
        return CODEC_ID_AAC;
    }

    Result AACEncoder::UpdateBitrate(int32_t bitrate)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Bitrate = bitrate;
        if (m_AACEncoder != nullptr)
        {
            aacEncoder_SetParam(m_AACEncoder, AACENC_BITRATE, static_cast<UINT>(bitrate));
        }
        return Result::OK;
    }

} // namespace nsdk::audio

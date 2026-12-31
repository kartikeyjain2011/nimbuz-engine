/*
 * NimbusStream SDK — AAC Audio Decoder (Implementation)
 * AMD ref: sdk/audio/decoders/AMFAudioDecoder.cpp + AudioDecoderAAC.cpp
 * Namespace: nsdk::audio
 *
 * Uses FDK-AAC (Fraunhofer) directly:
 *   - aacDecoder_Open(TT_MP4_RAW, 1) — raw AAC frames, single layer
 *   - aacDecoder_ConfigRaw(&asc, &ascSize, 1) — AudioSpecificConfig from init block
 *   - aacDecoder_Fill(handle, &buf, &bufSize, &bytesValid) — feed encoded data
 *   - aacDecoder_DecodeFrame(handle, outBuf, outBufSize, 0) — decode one frame
 *   - CStreamInfo* info = aacDecoder_GetStreamInfo(handle) — get decoded params
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "AACDecoder.h"
#include <cstring>

namespace nsdk::audio
{
    AACDecoder::AACDecoder()
    {
        m_Format = NAudioFormat::S16;   // FDK-AAC outputs S16 interleaved
    }

    AACDecoder::~AACDecoder()
    {
        Terminate();
    }

    Result AACDecoder::Init(NAudioFormat format, int32_t channels, int32_t layout,
                             int32_t samplingRate, const uint8_t* initBlock, size_t initBlockSize)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_Initialized)
        {
            // Internal cleanup without re-locking
            if (m_AACDecoder != nullptr)
            {
                aacDecoder_Close(m_AACDecoder);
                m_AACDecoder = nullptr;
            }
            m_OutputQueue.clear();
            m_Initialized = false;
        }

        Result baseResult = AudioDecodeEngine::Init(format, channels, layout, samplingRate, initBlock, initBlockSize);
        if (baseResult != Result::OK)
        {
            return baseResult;
        }

        // Open FDK-AAC decoder: raw AAC frames, single layer
        m_AACDecoder = aacDecoder_Open(TT_MP4_RAW, 1);
        if (m_AACDecoder == nullptr)
        {
            return Result::FAIL;
        }

        // Configure with AudioSpecificConfig if provided
        if (initBlock != nullptr && initBlockSize > 0)
        {
            UCHAR* confBuf = const_cast<UCHAR*>(initBlock);
            UINT confSize = static_cast<UINT>(initBlockSize);
            AAC_DECODER_ERROR err = aacDecoder_ConfigRaw(m_AACDecoder, &confBuf, &confSize);
            if (err != AAC_DEC_OK)
            {
                aacDecoder_Close(m_AACDecoder);
                m_AACDecoder = nullptr;
                return Result::FAIL;
            }
        }

        m_OutputQueue.clear();
        m_Initialized = true;
        m_Format = NAudioFormat::S16;

        return Result::OK;
    }

    void AACDecoder::Terminate()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (m_AACDecoder != nullptr)
        {
            aacDecoder_Close(m_AACDecoder);
            m_AACDecoder = nullptr;
        }
        m_OutputQueue.clear();
        m_Initialized = false;
    }

    Result AACDecoder::SubmitInput(const uint8_t* data, size_t dataSize, int64_t pts, int64_t duration)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (!m_Initialized || m_AACDecoder == nullptr)
        {
            return Result::NOT_INITIALIZED;
        }
        if (data == nullptr || dataSize == 0)
        {
            return Result::INVALID_ARG;
        }

        // Feed encoded data to decoder
        UCHAR* inBuf = const_cast<UCHAR*>(data);
        UINT inBufSize = static_cast<UINT>(dataSize);
        UINT bytesValid = inBufSize;

        AAC_DECODER_ERROR err = aacDecoder_Fill(m_AACDecoder, &inBuf, &inBufSize, &bytesValid);
        if (err != AAC_DEC_OK)
        {
            return Result::FAIL;
        }

        // Decode frame
        std::vector<INT_PCM> outBuf(MAX_DECODE_BUF / sizeof(INT_PCM));
        err = aacDecoder_DecodeFrame(m_AACDecoder, outBuf.data(),
                                      static_cast<INT>(outBuf.size()), 0);

        if (err == AAC_DEC_OK)
        {
            CStreamInfo* info = aacDecoder_GetStreamInfo(m_AACDecoder);
            if (info != nullptr && info->frameSize > 0)
            {
                int32_t totalSamples = info->frameSize * info->numChannels;
                size_t outBytes = static_cast<size_t>(totalSamples) * sizeof(INT_PCM);

                // Update decoder state from stream info
                m_Channels = info->numChannels;
                m_SamplingRate = info->sampleRate;
                m_FrameSamples = info->frameSize;

                DecodedFrame frame;
                frame.data.resize(outBytes);
                std::memcpy(frame.data.data(), outBuf.data(), outBytes);
                frame.pts = pts;
                frame.duration = (duration > 0) ? duration :
                    (static_cast<int64_t>(info->frameSize) * 10000000LL / info->sampleRate);
                m_OutputQueue.push_back(std::move(frame));
            }
        }
        else if (err != AAC_DEC_NOT_ENOUGH_BITS)
        {
            return Result::FAIL;
        }

        return Result::OK;
    }

    Result AACDecoder::QueryOutput(std::vector<uint8_t>& outputData, int64_t& pts, int64_t& duration)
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

    Result AACDecoder::Flush()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_OutputQueue.clear();
        // FDK-AAC doesn't have a dedicated flush, but we can drain remaining frames
        if (m_AACDecoder != nullptr)
        {
            std::vector<INT_PCM> outBuf(MAX_DECODE_BUF / sizeof(INT_PCM));
            // Try to decode any buffered data
            aacDecoder_DecodeFrame(m_AACDecoder, outBuf.data(),
                                    static_cast<INT>(outBuf.size()), AACDEC_FLUSH);
        }
        return Result::OK;
    }

    Result AACDecoder::Drain()
    {
        return Flush();
    }

    const char* AACDecoder::GetCodecName() const noexcept
    {
        return CODEC_AAC;
    }

} // namespace nsdk::audio

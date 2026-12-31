/*
 * NimbusStream SDK — Audio Input Pipeline (Client-Side Implementation)
 * AMD ref: sdk/audio/AudioInput.cpp (ssdk::audio::AudioInput)
 * Namespace: nsdk::audio
 *
 * Client-side pipeline: receive encoded → decode → deliver to Consumer.
 *
 * AMD's AudioInput uses AMF threading (AMFThread) and AMF buffer types.
 * We use std::thread + condition_variable and raw byte buffers.
 *
 * Codec selection: CreateDecoder maps codec name/ID to OpusDecoder,
 * AACDecoder, or PCMDecoder (matching AMD's AudioInput::CreateDecoder).
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "AudioInput.h"
#include "AudioCodecs.h"
#include "decoders/OpusDecoder.h"
#include "decoders/AACDecoder.h"
#include "decoders/PCMDecoder.h"

#include <sstream>
#include <chrono>
#include <cstring>

namespace nsdk::audio
{
    AudioInput::AudioInput(Consumer& sink)
        : m_Sink(sink)
    {
    }

    Result AudioInput::Init(const char* codecName, NAudioFormat format, uint32_t channels, uint32_t layout,
                             uint32_t samplingRate, const uint8_t* initBlock, size_t initBlockSize)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_Decoder != nullptr)
        {
            return Result::FAIL;    // Already initialized, call Terminate() first
        }

        Result result = CreateDecoder(codecName, m_Decoder);
        if (result != Result::OK)
        {
            return result;
        }

        result = m_Decoder->Init(format, static_cast<int32_t>(channels), static_cast<int32_t>(layout),
                                  static_cast<int32_t>(samplingRate), initBlock, initBlockSize);
        if (result != Result::OK)
        {
            m_Decoder = nullptr;
            return result;
        }

        m_Format = m_Decoder->GetFormat();
        m_Channels = static_cast<uint32_t>(m_Decoder->GetChannels());
        m_Layout = static_cast<uint32_t>(m_Decoder->GetLayout());
        m_SamplingRate = static_cast<uint32_t>(m_Decoder->GetSamplingRate());

        // Start pump thread
        m_StopRequested.store(false);
        m_PumpThreadObj = std::thread(&AudioInput::PumpThread, this);

        return Result::OK;
    }

    Result AudioInput::CreateDecoder(const char* codecName, AudioDecodeEngine::Ptr& decoder)
    {
        std::string name(codecName);
        std::stringstream aacNum, opusNum, pcmNum;
        aacNum << CODEC_AAC_FFMPEG_ID;
        opusNum << CODEC_OPUS_FFMPEG_ID;
        pcmNum << CODEC_PCM_FFMPEG_ID;

        if (name == CODEC_AAC || name == aacNum.str())
        {
            decoder = std::make_shared<AACDecoder>();
        }
        else if (name == CODEC_OPUS || name == opusNum.str())
        {
            decoder = std::make_shared<OpusDecoder>();
        }
        else if (name == CODEC_PCM || name == pcmNum.str())
        {
            decoder = std::make_shared<PCMDecoder>();
        }
        else
        {
            return Result::NOT_SUPPORTED;
        }

        return Result::OK;
    }

    Result AudioInput::Terminate()
    {
        // Stop pump thread
        {
            std::lock_guard<std::recursive_mutex> lock(m_InputMutex);
            m_StopRequested.store(true);
            m_InputCV.notify_all();
        }

        if (m_PumpThreadObj.joinable())
        {
            m_PumpThreadObj.join();
        }

        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            if (m_Decoder != nullptr)
            {
                m_Decoder->Terminate();
                m_Decoder = nullptr;
            }
            m_Format = NAudioFormat::UNKNOWN;
            m_Channels = DEFAULT_CHANNELS;
            m_Layout = AudioChannelLayout::LAYOUT_STEREO;
            m_SamplingRate = DEFAULT_SAMPLING_RATE;
        }

        {
            std::lock_guard<std::recursive_mutex> lock(m_InputMutex);
            m_InputQueue.clear();
        }

        return Result::OK;
    }

    bool AudioInput::IsCodecSupported(const char* codecName) const
    {
        AudioDecodeEngine::Ptr decoder;
        return CreateDecoder(codecName, decoder) == Result::OK;
    }

    NAudioFormat AudioInput::GetOutputFormat() const noexcept
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (m_Decoder != nullptr)
        {
            return m_Decoder->GetFormat();
        }
        return NAudioFormat::UNKNOWN;
    }

    uint32_t AudioInput::GetChannels() const noexcept
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_Channels;
    }

    uint32_t AudioInput::GetLayout() const noexcept
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_Layout;
    }

    uint32_t AudioInput::GetSamplingRate() const noexcept
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_SamplingRate;
    }

    Result AudioInput::SubmitInput(const uint8_t* data, size_t dataSize, int64_t pts, int64_t duration, bool discontinuity)
    {
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            if (m_Decoder == nullptr)
            {
                return Result::NOT_INITIALIZED;
            }
        }

        if (data == nullptr || dataSize == 0)
        {
            return Result::INVALID_ARG;
        }

        std::lock_guard<std::recursive_mutex> lock(m_InputMutex);
        if (m_InputQueue.size() >= MAX_INPUT_QUEUE_DEPTH)
        {
            return Result::INPUT_FULL;
        }

        InputBuffer buf;
        buf.data.assign(data, data + dataSize);
        buf.pts = pts;
        buf.duration = duration;
        buf.discontinuity = discontinuity;
        m_InputQueue.push_back(std::move(buf));
        m_InputCV.notify_one();

        return Result::OK;
    }

    void AudioInput::PumpThread()
    {
        while (!m_StopRequested.load())
        {
            InputBuffer buf;
            bool hasInput = false;

            {
                std::unique_lock<std::recursive_mutex> lock(m_InputMutex);
                m_InputCV.wait_for(lock, std::chrono::milliseconds(5),
                    [this] { return !m_InputQueue.empty() || m_StopRequested.load(); });

                if (m_StopRequested.load())
                {
                    break;
                }

                if (!m_InputQueue.empty())
                {
                    buf = std::move(m_InputQueue.front());
                    m_InputQueue.pop_front();
                    hasInput = true;
                }
            }

            if (hasInput)
            {
                AudioDecodeEngine::Ptr decoder;
                {
                    std::lock_guard<std::recursive_mutex> lock(m_Guard);
                    decoder = m_Decoder;
                }

                if (decoder != nullptr)
                {
                    // Handle discontinuity: flush decoder state
                    if (buf.discontinuity)
                    {
                        decoder->Flush();
                    }

                    // Submit encoded data to decoder
                    Result submitResult = decoder->SubmitInput(buf.data.data(), buf.data.size(),
                                                               buf.pts, buf.duration);

                    if (submitResult == Result::OK || submitResult == Result::NEED_MORE_INPUT)
                    {
                        // Poll decoded output
                        std::vector<uint8_t> outputData;
                        int64_t outPts = 0, outDuration = 0;

                        while (decoder->QueryOutput(outputData, outPts, outDuration) == Result::OK)
                        {
                            if (!outputData.empty())
                            {
                                m_Sink.OnAudioBuffer(outputData.data(), outputData.size(),
                                                      outPts, outDuration);
                            }
                        }
                    }
                }
            }
        }
    }

} // namespace nsdk::audio

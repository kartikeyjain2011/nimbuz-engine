/*
 * NimbusStream SDK — Audio Output Pipeline (Server-Side Implementation)
 * AMD ref: sdk/audio/AudioOutput.cpp (ssdk::audio::AudioOutput)
 * Namespace: nsdk::audio
 *
 * Server-side pipeline: capture → encode → send to all clients.
 *
 * AMD uses AMF's FFmpeg audio converter for resampling and an AMF
 * QueueThread for the pump. We use std::thread + condition_variable
 * and skip resampling when input/output rates match (common case for
 * cloud gaming where capture is already at 48kHz stereo).
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "AudioOutput.h"
#include <chrono>
#include <cstring>

namespace nsdk::audio
{
    using nsdk::transport_common::NBufferPtr;
    using nsdk::transport_common::NBuffer;

    AudioOutput::AudioOutput(TransmitterAdapter& transportAdapter, AudioEncodeEngine::Ptr encoder)
        : m_TransportAdapter(transportAdapter)
        , m_Encoder(std::move(encoder))
    {
    }

    AudioOutput::~AudioOutput()
    {
        Terminate();
        m_Encoder = nullptr;
    }

    Result AudioOutput::Init(NAudioFormat inputFormat, int32_t inputSamplingRate, int32_t inputChannels, int32_t inputLayout,
                              int32_t outputSamplingRate, int32_t outputChannels, int32_t outputLayout, int32_t bitrate)
    {
        Terminate();

        Result result = Result::OK;

        if (m_Encoder != nullptr)
        {
            result = InitializeEncoder(outputSamplingRate, outputChannels, outputLayout, bitrate);
        }

        if (result == Result::OK)
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            m_InputFormat = inputFormat;
            m_OutputFormat = (m_Encoder != nullptr) ? m_Encoder->GetFormat() : inputFormat;
            m_InputSamplingRate = inputSamplingRate;
            m_OutputSamplingRate = (m_Encoder != nullptr) ? m_Encoder->GetSamplingRate() : outputSamplingRate;
            m_InputChannels = inputChannels;
            m_OutputChannels = (m_Encoder != nullptr) ? m_Encoder->GetChannels() : outputChannels;
            m_InputLayout = inputLayout;
            m_OutputLayout = (m_Encoder != nullptr) ? m_Encoder->GetLayout() : outputLayout;
            m_SequenceNumber = 0;
            m_ExpectedPts = 0;
            m_Discontinuity = false;
            m_Initialized = true;
        }

        if (result == Result::OK)
        {
            // Start pump thread
            m_StopRequested.store(false);
            m_PumpThread = std::thread(&AudioOutput::PumpThread, this);
        }

        return result;
    }

    Result AudioOutput::InitializeEncoder(int32_t outputSamplingRate, int32_t outputChannels, int32_t outputLayout, int32_t bitrate)
    {
        Result result = Result::OK;

        if (m_Encoder != nullptr)
        {
            result = m_Encoder->Init(outputChannels, outputLayout, outputSamplingRate, bitrate);
            if (result != Result::OK)
            {
                return result;
            }

            // Save extradata (e.g. OpusHead, AudioSpecificConfig)
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            m_Encoder->GetExtraData(m_ExtraData);
            m_InitID = std::chrono::high_resolution_clock::now().time_since_epoch().count();
        }

        return result;
    }

    Result AudioOutput::Terminate()
    {
        // Stop pump thread
        {
            std::lock_guard<std::recursive_mutex> lock(m_QueueMutex);
            m_StopRequested.store(true);
            m_QueueCV.notify_all();
        }

        if (m_PumpThread.joinable())
        {
            m_PumpThread.join();
        }

        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            m_InputFormat = NAudioFormat::UNKNOWN;
            m_OutputFormat = NAudioFormat::UNKNOWN;
            m_InputSamplingRate = DEFAULT_SAMPLING_RATE;
            m_OutputSamplingRate = DEFAULT_SAMPLING_RATE;
            m_InputChannels = DEFAULT_CHANNELS;
            m_OutputChannels = DEFAULT_CHANNELS;
            m_InputLayout = DEFAULT_LAYOUT;
            m_OutputLayout = DEFAULT_LAYOUT;
            m_SequenceNumber = 0;
            m_ExpectedPts = 0;
            m_Initialized = false;
        }

        {
            std::lock_guard<std::recursive_mutex> lock(m_QueueMutex);
            m_InputQueue.clear();
        }

        if (m_Encoder != nullptr)
        {
            m_Encoder->Terminate();
        }

        return Result::OK;
    }

    Result AudioOutput::SetBitrate(int32_t bitrate)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (m_Encoder != nullptr)
        {
            return m_Encoder->UpdateBitrate(bitrate);
        }
        return Result::OK;
    }

    Result AudioOutput::SubmitInput(const uint8_t* data, size_t dataSize, int64_t pts, int64_t duration)
    {
        if (data == nullptr || dataSize == 0)
        {
            return Result::INVALID_ARG;
        }

        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            if (!m_Initialized)
            {
                return Result::NOT_INITIALIZED;
            }

            // Detect PTS discontinuity (AMD: AudioOutput::SubmitInput discontinuity detection)
            if (m_ExpectedPts != 0 && pts != m_ExpectedPts)
            {
                m_Discontinuity = true;
                if (m_Encoder != nullptr)
                {
                    m_Encoder->Flush();
                }
            }
        }

        // Enqueue for pump thread
        {
            std::lock_guard<std::recursive_mutex> lock(m_QueueMutex);
            if (m_InputQueue.size() >= MAX_INPUT_QUEUE_DEPTH)
            {
                return Result::INPUT_FULL;
            }

            InputBuffer buf;
            buf.data.assign(data, data + dataSize);
            buf.pts = pts;
            buf.duration = duration;
            m_InputQueue.push_back(std::move(buf));
            m_QueueCV.notify_one();
        }

        // AMD: advance only after the buffer was accepted, so a buffer refused
        // with INPUT_FULL is seen as a discontinuity by the next one.
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            m_ExpectedPts = pts + duration;
        }

        return Result::OK;
    }

    Result AudioOutput::EncodeAndSendBuffer(const uint8_t* data, size_t dataSize, int64_t pts, int64_t duration)
    {
        if (m_Encoder != nullptr)
        {
            // AMD inserts an audio converter whenever the capture format differs
            // from the encoder's. S16 -> FLT is the pairing that occurs here
            // (WASAPI/ALSA capture, Opus encoder); without it the encoder would
            // read the int16 bytes as floats.
            std::vector<uint8_t> converted;
            if (m_InputFormat == NAudioFormat::S16 && m_Encoder->GetFormat() == NAudioFormat::FLT)
            {
                const size_t sampleCount = dataSize / sizeof(int16_t);
                converted.resize(sampleCount * sizeof(float));
                for (size_t i = 0; i < sampleCount; ++i)
                {
                    int16_t s16 = 0;
                    std::memcpy(&s16, data + i * sizeof(int16_t), sizeof(int16_t));
                    const float sample = static_cast<float>(s16) / 32768.0f;
                    std::memcpy(converted.data() + i * sizeof(float), &sample, sizeof(float));
                }
                data = converted.data();
                dataSize = converted.size();
            }

            // Submit to encoder
            Result submitResult = m_Encoder->SubmitInput(data, dataSize, pts, duration);
            if (submitResult != Result::OK && submitResult != Result::NEED_MORE_INPUT)
            {
                return submitResult;
            }

            // Poll all available output
            std::vector<uint8_t> encodedData;
            int64_t outPts = 0, outDuration = 0;
            while (m_Encoder->QueryOutput(encodedData, outPts, outDuration) == Result::OK)
            {
                SendBufferToAllClients(encodedData, outPts, outDuration);
            }
        }
        else
        {
            // No encoder: send raw PCM directly
            std::vector<uint8_t> rawData(data, data + dataSize);
            SendBufferToAllClients(rawData, pts, duration);
        }

        return Result::OK;
    }

    transport_common::Result AudioOutput::SendBufferToAllClients(const std::vector<uint8_t>& encodedData,
                                                                   int64_t pts, int64_t duration)
    {
        int64_t sequenceNumber;
        bool discontinuity;
        bool sendInit = false;
        const char* codecName;
        int32_t outChannels, outLayout, outSamplingRate;
        NAudioFormat outFormat;
        transport_common::InitID initID;
        std::vector<uint8_t> extraData;

        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            codecName = (m_Encoder != nullptr) ? m_Encoder->GetCodecID() : CODEC_ID_PCM;
            sequenceNumber = m_SequenceNumber++;
            discontinuity = m_Discontinuity;
            m_Discontinuity = false;

            if (m_LastRetrievedExtraDataID != m_InitID)
            {
                m_LastRetrievedExtraDataID = m_InitID;
                sendInit = true;
            }

            initID = m_InitID;
            outChannels = m_OutputChannels;
            outLayout = m_OutputLayout;
            outFormat = m_OutputFormat;
            outSamplingRate = m_OutputSamplingRate;
            extraData = m_ExtraData;
        }

        if (sendInit)
        {
            m_TransportAdapter.SendAudioInit(codecName, initID, static_cast<uint32_t>(outChannels),
                                              static_cast<uint32_t>(outLayout), outFormat,
                                              static_cast<uint32_t>(outSamplingRate), extraData);
        }

        // Create a transmittable buffer and send
        // NBuffer::data is shared_ptr<vector<uint8_t>>, construct correctly
        auto bufData = std::make_shared<std::vector<uint8_t>>(encodedData);
        auto buffer = std::make_shared<NBuffer>(bufData, pts, duration);

        transport_common::TransmittableAudioBuffer transmittable(buffer, sequenceNumber, discontinuity);
        return m_TransportAdapter.SendAudioBuffer(transmittable);
    }

    void AudioOutput::PumpThread()
    {
        while (!m_StopRequested.load())
        {
            InputBuffer buf;
            {
                std::unique_lock<std::recursive_mutex> lock(m_QueueMutex);
                m_QueueCV.wait_for(lock, std::chrono::milliseconds(10),
                    [this] { return !m_InputQueue.empty() || m_StopRequested.load(); });

                if (m_StopRequested.load())
                {
                    break;
                }

                if (m_InputQueue.empty())
                {
                    continue;
                }

                buf = std::move(m_InputQueue.front());
                m_InputQueue.pop_front();
            }

            EncodeAndSendBuffer(buf.data.data(), buf.data.size(), buf.pts, buf.duration);
        }
    }

} // namespace nsdk::audio

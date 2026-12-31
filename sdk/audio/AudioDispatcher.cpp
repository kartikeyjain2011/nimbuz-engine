/*
 * NimbusStream SDK — Audio Dispatcher (Implementation)
 * AMD ref: sdk/audio/AudioDispatcher.cpp (ssdk::audio::AudioDispatcher)
 * Namespace: nsdk::audio
 *
 * Routes incoming audio from transport layer to the correct pipeline.
 *
 * AMD pattern:
 *   - OnAudioInit: look up pipeline by streamID, allocate AMFBuffer for
 *     init block, call pipeline->OnInputChanged()
 *   - OnAudioBuffer: look up pipeline by streamID, extract AMFBuffer,
 *     set PTS/duration, call pipeline->SubmitInput()
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "AudioDispatcher.h"
#include <cstring>

namespace nsdk::audio
{
    using nsdk::transport_common::NBufferPtr;
    using nsdk::transport_common::NBuffer;

    AudioDispatcher::AudioDispatcher(AudioReceiverPipeline::Ptr pipeline)
        : m_DefaultPipeline(std::move(pipeline))
    {
    }

    bool AudioDispatcher::OnAudioInit(const char* codec, transport_common::StreamID streamID, int64_t initID,
                                       uint32_t channels, uint32_t layout, uint32_t samplingRate, NAudioFormat format,
                                       const void* initBlock, size_t initBlockSize)
    {
        if (m_DefaultPipeline == nullptr)
        {
            return false;
        }

        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        // Find pipeline for this stream
        AudioReceiverPipeline::Ptr pipeline;
        auto it = m_StreamHandlers.find(streamID);
        if (it != m_StreamHandlers.end())
        {
            pipeline = it->second;
        }
        else
        {
            // Use default pipeline for unregistered streams
            pipeline = m_DefaultPipeline;
        }

        if (pipeline == nullptr)
        {
            return false;
        }

        // Convert init block to vector
        std::vector<uint8_t> initBlockVec;
        if (initBlock != nullptr && initBlockSize > 0)
        {
            initBlockVec.resize(initBlockSize);
            std::memcpy(initBlockVec.data(), initBlock, initBlockSize);
        }

        Result result = pipeline->OnInputChanged(codec, initID, channels, layout, samplingRate, format, initBlockVec);
        return (result == Result::OK);
    }

    void AudioDispatcher::OnAudioBuffer(transport_common::StreamID streamID,
                                          const transport_common::ReceivableAudioBuffer& buffer)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        // Find pipeline for this stream
        AudioReceiverPipeline::Ptr pipeline;
        auto it = m_StreamHandlers.find(streamID);
        if (it != m_StreamHandlers.end())
        {
            pipeline = it->second;
        }
        else
        {
            pipeline = m_DefaultPipeline;
        }

        if (pipeline == nullptr)
        {
            return;
        }

        // Extract buffer data
        NBufferPtr inputBuf;
        const_cast<transport_common::ReceivableAudioBuffer&>(buffer).GetBuffer(&inputBuf);
        if (inputBuf != nullptr && inputBuf->data != nullptr && !inputBuf->data->empty())
        {
            pipeline->SubmitInput(inputBuf->data->data(), inputBuf->data->size(),
                                   buffer.GetPts(), buffer.GetDuration(), buffer.IsDiscontinuity());
        }
    }

    void AudioDispatcher::RegisterStream(transport_common::StreamID streamID, AudioReceiverPipeline::Ptr pipeline)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_StreamHandlers[streamID] = std::move(pipeline);
    }

    void AudioDispatcher::UnregisterStream(transport_common::StreamID streamID)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_StreamHandlers.erase(streamID);
    }

} // namespace nsdk::audio

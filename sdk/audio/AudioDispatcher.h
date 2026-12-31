/*
 * NimbusStream SDK — Audio Dispatcher
 * AMD ref: sdk/audio/AudioDispatcher.h (ssdk::audio::AudioDispatcher)
 * Namespace: nsdk::audio
 *
 * AMD's AudioDispatcher implements ClientTransport::AudioReceiverCallback
 * and routes incoming audio init blocks and buffers to the correct
 * AudioReceiverPipeline based on stream ID.
 *
 * It inherits from util::AVDispatcher which manages a map of
 * streamID → pipeline instances.
 *
 * NimbusStream version:
 *   - Implements the same callback interface for transport layer
 *   - Routes audio init and buffer events to AudioReceiverPipeline
 *   - Manages stream → pipeline mapping
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "AudioReceiverPipeline.h"
#include "transports/transport-common/ClientTransport.h"

#include <memory>
#include <mutex>
#include <unordered_map>

namespace nsdk::audio
{
    class AudioDispatcher
        : public transport_common::ClientTransport::AudioReceiverCallback
    {
    public:
        typedef std::unique_ptr<AudioDispatcher> Ptr;

    public:
        AudioDispatcher(AudioReceiverPipeline::Ptr pipeline);
        AudioDispatcher(const AudioDispatcher&) = delete;
        AudioDispatcher& operator=(const AudioDispatcher&) = delete;

        // Called when an audio codec init block is received from the server
        // AMD: AudioDispatcher::OnAudioInit(codec, streamID, initID, channels, layout, samplingRate, format, initBlock, initBlockSize)
        bool OnAudioInit(const char* codec, transport_common::StreamID streamID, int64_t initID,
                         uint32_t channels, uint32_t layout, uint32_t samplingRate, NAudioFormat format,
                         const void* initBlock, size_t initBlockSize) override;

        // Called when an audio buffer is received from the server
        // AMD: AudioDispatcher::OnAudioBuffer(streamID, buffer)
        void OnAudioBuffer(transport_common::StreamID streamID,
                           const transport_common::ReceivableAudioBuffer& buffer) override;

        // Register a pipeline for a specific stream ID
        void RegisterStream(transport_common::StreamID streamID, AudioReceiverPipeline::Ptr pipeline);

        // Unregister a stream
        void UnregisterStream(transport_common::StreamID streamID);

    private:
        mutable std::recursive_mutex                  m_Guard;

        // Default pipeline (for single-stream case)
        AudioReceiverPipeline::Ptr          m_DefaultPipeline;

        // Stream → pipeline mapping (for multi-stream)
        typedef std::unordered_map<transport_common::StreamID, AudioReceiverPipeline::Ptr> StreamPipelineMap;
        StreamPipelineMap                   m_StreamHandlers;
    };

} // namespace nsdk::audio

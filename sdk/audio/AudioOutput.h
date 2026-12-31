/*
 * NimbusStream SDK — Audio Output Pipeline (Server-Side)
 * AMD ref: sdk/audio/AudioOutput.h (ssdk::audio::AudioOutput)
 * Namespace: nsdk::audio
 *
 * AMD's AudioOutput is the server-side audio pipeline:
 *   capture → optional resample/convert → encode → send to all clients
 *
 * It owns an AudioEncodeEngine, a TransmitterAdapter, and an optional
 * audio converter (AMD uses FFmpeg's audio converter component).
 * A pump thread pulls from an input queue, converts, encodes, and sends.
 *
 * NimbusStream replaces:
 *   - AMF audio converter → libsamplerate (SRC) for resampling
 *   - AMF threading → std::thread + std::condition_variable_any
 *   - AMF buffer types → raw PCM byte buffers
 *   - amf::AMFContext → not needed (no AMF dependency)
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
#endif

#include "encoders/AudioEncodeEngine.h"
#include "AudioTransmitterAdapter.h"

#include <memory>
#include <mutex>
#include <thread>
#include <condition_variable>
#include <deque>
#include <atomic>
#include <vector>

namespace nsdk::audio
{
    class AudioOutput
    {
    public:
        typedef std::shared_ptr<AudioOutput> Ptr;

        static constexpr int32_t DEFAULT_SAMPLING_RATE  = 48000;
        static constexpr int32_t DEFAULT_CHANNELS       = 2;
        static constexpr int32_t DEFAULT_LAYOUT         = AudioChannelLayout::LAYOUT_STEREO;

    public:
        AudioOutput(TransmitterAdapter& transportAdapter, AudioEncodeEngine::Ptr encoder);
        ~AudioOutput();

        // Initialize the audio output pipeline
        // AMD: AudioOutput::Init(inputFormat, inputSamplingRate, inputChannels, inputLayout,
        //                        outputSamplingRate, outputChannels, outputLayout, bitrate)
        Result Init(NAudioFormat inputFormat, int32_t inputSamplingRate, int32_t inputChannels, int32_t inputLayout,
                    int32_t outputSamplingRate, int32_t outputChannels, int32_t outputLayout, int32_t bitrate);

        Result Terminate();

        // Submit captured PCM audio for encoding and transmission
        // AMD: AudioOutput::SubmitInput(AMFAudioBuffer*)
        Result SubmitInput(const uint8_t* data, size_t dataSize, int64_t pts, int64_t duration);

        // Dynamic bitrate update
        Result SetBitrate(int32_t bitrate);

    private:
        // Initialize the encoder with output parameters
        Result InitializeEncoder(int32_t outputSamplingRate, int32_t outputChannels, int32_t outputLayout, int32_t bitrate);

        // Encode and send a buffer to all connected clients
        Result EncodeAndSendBuffer(const uint8_t* data, size_t dataSize, int64_t pts, int64_t duration);

        // Send encoded buffer to all clients via transport adapter
        transport_common::Result SendBufferToAllClients(const std::vector<uint8_t>& encodedData,
                                                         int64_t pts, int64_t duration);

        // Pump thread function
        void PumpThread();

        // Input buffer for the queue
        struct InputBuffer
        {
            std::vector<uint8_t>    data;
            int64_t                 pts         = 0;
            int64_t                 duration    = 0;
        };

        mutable std::recursive_mutex              m_Guard;

        bool                            m_Initialized       = false;
        TransmitterAdapter&             m_TransportAdapter;
        AudioEncodeEngine::Ptr          m_Encoder;

        // Input queue + pump thread
        std::deque<InputBuffer>         m_InputQueue;
        std::recursive_mutex                      m_QueueMutex;
        std::condition_variable_any         m_QueueCV;
        std::thread                     m_PumpThread;
        std::atomic<bool>               m_StopRequested{false};

        // Audio parameters
        NAudioFormat                    m_InputFormat        = NAudioFormat::UNKNOWN;
        NAudioFormat                    m_OutputFormat       = NAudioFormat::UNKNOWN;
        int32_t                         m_InputSamplingRate  = DEFAULT_SAMPLING_RATE;
        int32_t                         m_OutputSamplingRate = DEFAULT_SAMPLING_RATE;
        int32_t                         m_InputChannels      = DEFAULT_CHANNELS;
        int32_t                         m_OutputChannels     = DEFAULT_CHANNELS;
        int32_t                         m_InputLayout        = DEFAULT_LAYOUT;
        int32_t                         m_OutputLayout       = DEFAULT_LAYOUT;

        // Extradata for codec init
        std::vector<uint8_t>            m_ExtraData;
        transport_common::InitID        m_InitID            = 0;
        transport_common::InitID        m_LastRetrievedExtraDataID = 0;

        int64_t                         m_SequenceNumber    = 0;
        bool                            m_Discontinuity     = false;
        int64_t                         m_ExpectedPts       = 0;

        static constexpr size_t         MAX_INPUT_QUEUE_DEPTH = 60;
    };

} // namespace nsdk::audio

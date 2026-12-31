/*
 * NimbusStream SDK — Android AAudio Presenter (Implementation)
 * AMD ref: sdk/audio/android/AudioPresenterAndroid.cpp (ssdk::audio::AudioPresenterAndroid)
 * Namespace: nsdk::audio
 *
 * Uses Android AAudio API for low-latency audio playback:
 *   - AAudioStreamBuilder_openStream() to create output stream
 *   - Data callback fills audio buffer from internal queue
 *   - Error callback handles stream disconnection/recovery
 *   - Primer pre-buffers audio before starting playback
 *
 * AMD's version uses AMF buffer types and AMF threading primitives.
 * We use std::recursive_mutex and raw byte buffers.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#if defined(__ANDROID__)

#include "AAudioPresenter.h"
#include <cstring>
#include <algorithm>
#include <chrono>

namespace nsdk::audio
{
    AAudioPresenter::~AAudioPresenter()
    {
        Terminate();
    }

    Result AAudioPresenter::Init()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_Initialized.load())
        {
            return Result::OK;
        }

        AAudioStreamBuilder* builder = nullptr;
        aaudio_result_t result = AAudio_createStreamBuilder(&builder);
        if (result != AAUDIO_OK || builder == nullptr)
        {
            return Result::FAIL;
        }

        AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
        AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
        AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
        AAudioStreamBuilder_setSampleRate(builder, m_Config.sampleRate);
        AAudioStreamBuilder_setChannelCount(builder, m_Config.channels);
        AAudioStreamBuilder_setFormat(builder, m_Config.sampleFormat);
        AAudioStreamBuilder_setDataCallback(builder, DataCallback, this);
        AAudioStreamBuilder_setErrorCallback(builder, ErrorCallback, this);

        result = AAudioStreamBuilder_openStream(builder, &m_Stream);
        AAudioStreamBuilder_delete(builder);

        if (result != AAUDIO_OK || m_Stream == nullptr)
        {
            m_Stream = nullptr;
            return Result::FAIL;
        }

        m_BufferCapacity = AAudioStream_getBufferCapacityInFrames(m_Stream);
        m_CurrentBufferSize = AAudioStream_getBufferSizeInFrames(m_Stream);

        // Prime with 40ms of audio to prevent initial underruns
        int bytesPerFrame = m_Config.channels * GetBytesPerSample();
        m_PrimerBytesRemaining = static_cast<size_t>(m_Config.sampleRate) * 40 / 1000 * bytesPerFrame;

        m_FirstBuffer = true;
        m_UnderrunCount = 0;
        m_Initialized.store(true);

        return Result::OK;
    }

    Result AAudioPresenter::Terminate()
    {
        m_Playing.store(false);
        m_Initialized.store(false);

        if (m_Stream != nullptr)
        {
            AAudioStream_requestStop(m_Stream);
            AAudioStream_close(m_Stream);
            m_Stream = nullptr;
        }

        {
            std::lock_guard<std::recursive_mutex> lock(m_BufferGuard);
            m_InputQueue.clear();
            m_BytesInQueue = 0;
        }

        return Result::OK;
    }

    Result AAudioPresenter::GetDescription(int64_t& bitRate, int64_t& sampleRate, int64_t& channels,
                                            int64_t& format, int64_t& layout, int64_t& blockAlign) const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        int bytesPerSample = GetBytesPerSample();
        sampleRate = m_Config.sampleRate;
        channels = m_Config.channels;
        format = static_cast<int64_t>(m_Config.sampleFormat);
        layout = m_Config.layout;
        blockAlign = m_Config.channels * bytesPerSample;
        bitRate = sampleRate * channels * bytesPerSample * 8;

        return Result::OK;
    }

    Result AAudioPresenter::SetSampleRate(int32_t sampleRate)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Config.sampleRate = sampleRate;
        return Result::OK;
    }

    Result AAudioPresenter::SetFormat(NAudioFormat format)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        switch (format)
        {
        case NAudioFormat::S16:
        case NAudioFormat::S16P:
            m_Config.sampleFormat = AAUDIO_FORMAT_PCM_I16;
            break;
        case NAudioFormat::FLT:
        case NAudioFormat::FLTP:
            m_Config.sampleFormat = AAUDIO_FORMAT_PCM_FLOAT;
            break;
        default:
            m_Config.sampleFormat = AAUDIO_FORMAT_PCM_I16;
            break;
        }
        return Result::OK;
    }

    Result AAudioPresenter::SetChannels(int32_t numChannels)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Config.channels = numChannels;
        return Result::OK;
    }

    Result AAudioPresenter::SetLayout(int32_t layout)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Config.layout = layout;
        return Result::OK;
    }

    Result AAudioPresenter::SubmitInput(const uint8_t* pcmData, size_t dataSize, int64_t pts, int64_t duration)
    {
        if (!m_Initialized.load())
        {
            return Result::NOT_INITIALIZED;
        }

        if (pcmData == nullptr || dataSize == 0)
        {
            return Result::INVALID_ARG;
        }

        {
            std::lock_guard<std::recursive_mutex> lock(m_BufferGuard);

            BufferDescriptor desc;
            desc.data.assign(pcmData, pcmData + dataSize);
            desc.offset = 0;
            desc.pts = pts;
            desc.duration = duration;
            m_InputQueue.push_back(std::move(desc));
            m_BytesInQueue += dataSize;
        }

        // Start playback once we have enough primed data
        if (!m_Playing.load() && m_Initialized.load())
        {
            std::lock_guard<std::recursive_mutex> lock(m_BufferGuard);
            if (m_BytesInQueue >= m_PrimerBytesRemaining)
            {
                if (m_Stream != nullptr)
                {
                    aaudio_result_t result = AAudioStream_requestStart(m_Stream);
                    if (result == AAUDIO_OK)
                    {
                        m_Playing.store(true);
                    }
                }
            }
        }

        return Result::OK;
    }

    Result AAudioPresenter::Flush()
    {
        {
            std::lock_guard<std::recursive_mutex> lock(m_BufferGuard);
            m_InputQueue.clear();
            m_BytesInQueue = 0;
        }

        if (m_Stream != nullptr && m_Playing.load())
        {
            AAudioStream_requestPause(m_Stream);
            AAudioStream_requestFlush(m_Stream);
            m_Playing.store(false);
        }

        m_FirstBuffer = true;
        return Result::OK;
    }

    Result AAudioPresenter::Resume()
    {
        if (m_Stream != nullptr && m_Initialized.load())
        {
            aaudio_result_t result = AAudioStream_requestStart(m_Stream);
            if (result == AAUDIO_OK)
            {
                m_Playing.store(true);
                return Result::OK;
            }
        }
        return Result::FAIL;
    }

    Result AAudioPresenter::Pause()
    {
        if (m_Stream != nullptr && m_Playing.load())
        {
            AAudioStream_requestPause(m_Stream);
            m_Playing.store(false);
            return Result::OK;
        }
        return Result::OK;
    }

    bool AAudioPresenter::IsPlaying() const
    {
        return m_Playing.load();
    }

    aaudio_data_callback_result_t AAudioPresenter::DataCallback(AAudioStream* stream, void* userData,
                                                                  void* audioData, int32_t numFrames)
    {
        AAudioPresenter* self = static_cast<AAudioPresenter*>(userData);
        if (self == nullptr)
        {
            return AAUDIO_CALLBACK_RESULT_STOP;
        }

        self->PlayRequestedSamples(static_cast<uint8_t*>(audioData), numFrames);
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }

    void AAudioPresenter::ErrorCallback(AAudioStream* stream, void* userData, aaudio_result_t error)
    {
        AAudioPresenter* self = static_cast<AAudioPresenter*>(userData);
        if (self != nullptr)
        {
            self->m_Playing.store(false);
            // Stream will be recreated on next Init() call
        }
    }

    int AAudioPresenter::GetBytesPerSample() const
    {
        switch (m_Config.sampleFormat)
        {
        case AAUDIO_FORMAT_PCM_I16:     return 2;
        case AAUDIO_FORMAT_PCM_FLOAT:   return 4;
        default:                        return 2;
        }
    }

    void AAudioPresenter::PlayRequestedSamples(uint8_t* buf, int32_t numFrames)
    {
        int bytesPerFrame = m_Config.channels * GetBytesPerSample();
        int32_t bytesRequested = numFrames * bytesPerFrame;
        int32_t bytesFilled = 0;

        std::lock_guard<std::recursive_mutex> lock(m_BufferGuard);

        while (bytesFilled < bytesRequested && !m_InputQueue.empty())
        {
            BufferDescriptor& front = m_InputQueue.front();
            size_t available = front.data.size() - front.offset;
            size_t needed = static_cast<size_t>(bytesRequested - bytesFilled);
            size_t toCopy = std::min(available, needed);

            std::memcpy(buf + bytesFilled, front.data.data() + front.offset, toCopy);
            front.offset += toCopy;
            bytesFilled += static_cast<int32_t>(toCopy);
            m_BytesInQueue -= toCopy;

            if (front.offset >= front.data.size())
            {
                m_InputQueue.pop_front();
            }
        }

        // Fill remaining with silence if queue is empty (underrun)
        if (bytesFilled < bytesRequested)
        {
            std::memset(buf + bytesFilled, 0, static_cast<size_t>(bytesRequested - bytesFilled));
            ++m_UnderrunCount;
        }
    }

} // namespace nsdk::audio

#endif // __ANDROID__

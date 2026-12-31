/*
 * NimbusStream SDK — PulseAudio Presenter (Client Playback)
 *
 * AMD ref: amf/public/samples/CPPSamples/common/AudioPresenterLinux.cpp
 * Namespace: nsdk::audio
 *
 * Plays decoded PCM audio via PulseAudio simple API.
 * pa_simple_write() is blocking — it returns when the data has been
 * written to the PulseAudio buffer, which provides natural backpressure
 * for AV sync (audio clock is the master).
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#if defined(__linux__) && !defined(__ANDROID__)

#include "PulseAudioPresenter.h"

#include <iostream>
#include <cstring>

namespace nsdk::audio
{

PulseAudioPresenter::PulseAudioPresenter()
    : m_Config{}
{
}

PulseAudioPresenter::PulseAudioPresenter(const Config& config)
    : m_Config(config)
{
}

PulseAudioPresenter::~PulseAudioPresenter()
{
    Terminate();
}

Result PulseAudioPresenter::Init()
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);

    if (m_PaStream != nullptr)
    {
        return Result::OK;  // Already initialized
    }

    pa_sample_spec spec = {};
    spec.format   = m_Config.format;
    spec.rate     = m_Config.sampleRate;
    spec.channels = static_cast<uint8_t>(m_Config.channels);

    // Buffer attributes for low-latency playback
    // Target ~40ms buffer (2 frames at 48kHz stereo S16LE)
    pa_buffer_attr bufAttr = {};
    uint32_t frameSize = pa_frame_size(&spec);
    bufAttr.maxlength = static_cast<uint32_t>(-1);  // Server default
    bufAttr.tlength   = frameSize * spec.rate / 25;  // ~40ms
    bufAttr.prebuf    = frameSize * spec.rate / 50;  // ~20ms prebuffer
    bufAttr.minreq    = frameSize * spec.rate / 100; // ~10ms minimum request
    bufAttr.fragsize  = static_cast<uint32_t>(-1);   // N/A for playback

    int error = 0;
    m_PaStream = pa_simple_new(
        nullptr,                    // Default server
        "NimbusStreamClient",       // Application name
        PA_STREAM_PLAYBACK,
        nullptr,                    // Default device
        "Game Audio",               // Stream description
        &spec,
        nullptr,                    // Default channel map
        &bufAttr,
        &error);

    if (m_PaStream == nullptr)
    {
        std::cerr << "[PulseAudioPresenter] pa_simple_new failed: "
                  << pa_strerror(error) << "\n";
        return Result::FAIL;
    }

    m_Initialized.store(true);
    m_Paused.store(false);

    std::cerr << "[PulseAudioPresenter] Initialized: "
              << m_Config.sampleRate << " Hz, "
              << m_Config.channels << " ch, "
              << (m_Config.format == PA_SAMPLE_S16LE ? "S16LE" :
                  m_Config.format == PA_SAMPLE_FLOAT32LE ? "F32LE" : "other")
              << "\n";

    return Result::OK;
}

Result PulseAudioPresenter::Terminate()
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);

    m_Initialized.store(false);

    if (m_PaStream != nullptr)
    {
        // Drain remaining audio before closing
        int error = 0;
        pa_simple_drain(m_PaStream, &error);
        pa_simple_free(m_PaStream);
        m_PaStream = nullptr;
    }

    return Result::OK;
}

Result PulseAudioPresenter::SubmitInput(const uint8_t* pcmData, size_t dataSize,
                                         int64_t /*pts*/, int64_t /*duration*/)
{
    if (!m_Initialized.load() || m_Paused.load())
    {
        return Result::OK;  // Silently drop while paused
    }

    std::lock_guard<std::recursive_mutex> lock(m_Guard);

    if (m_PaStream == nullptr || pcmData == nullptr || dataSize == 0)
    {
        return Result::FAIL;
    }

    int error = 0;
    if (pa_simple_write(m_PaStream, pcmData, dataSize, &error) < 0)
    {
        std::cerr << "[PulseAudioPresenter] pa_simple_write failed: "
                  << pa_strerror(error) << "\n";
        return Result::FAIL;
    }

    return Result::OK;
}

Result PulseAudioPresenter::Flush()
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);

    if (m_PaStream != nullptr)
    {
        int error = 0;
        if (pa_simple_flush(m_PaStream, &error) < 0)
        {
            std::cerr << "[PulseAudioPresenter] pa_simple_flush failed: "
                      << pa_strerror(error) << "\n";
            return Result::FAIL;
        }
    }

    return Result::OK;
}

Result PulseAudioPresenter::GetDescription(int64_t& bitRate, int64_t& sampleRate,
                                            int64_t& channels, int64_t& format,
                                            int64_t& layout, int64_t& blockAlign) const
{
    sampleRate = m_Config.sampleRate;
    channels   = m_Config.channels;
    format     = static_cast<int64_t>(m_Config.format);
    layout     = 0x3;  // SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT (stereo)

    int bitsPerSample = 16;
    if (m_Config.format == PA_SAMPLE_FLOAT32LE) bitsPerSample = 32;
    else if (m_Config.format == PA_SAMPLE_S32LE) bitsPerSample = 32;

    blockAlign = (bitsPerSample / 8) * m_Config.channels;
    bitRate    = sampleRate * channels * bitsPerSample;

    return Result::OK;
}

Result PulseAudioPresenter::Resume()
{
    m_Paused.store(false);
    return Result::OK;
}

Result PulseAudioPresenter::Pause()
{
    m_Paused.store(true);

    // Flush buffered audio so resume doesn't play stale data
    Flush();

    return Result::OK;
}

} // namespace nsdk::audio

#endif // __linux__ && !__ANDROID__

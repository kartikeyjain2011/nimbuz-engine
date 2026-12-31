/*
 * NimbusStream SDK — PulseAudio Capture (Linux Implementation)
 * AMD ref: AMFAudioCapture component internals
 * Namespace: nsdk::audio
 *
 * Captures desktop audio via PulseAudio's simple API by recording from
 * the monitor source of the default sink. This gives us loopback capture
 * of all audio playing on the system — exactly what cloud gaming needs.
 *
 * The capture thread reads 20ms frames (960 samples @ 48kHz) and delivers
 * them via callback to the AudioOutput pipeline for encoding and transport.
 *
 * PTS is tracked in 100ns units (AMF convention) starting from 0.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifndef _WIN32

#include "PulseAudioCapture.h"

#include <pulse/pulseaudio.h>
#include <iostream>
#include <cstring>
#include <chrono>

namespace nsdk::audio
{
    PulseAudioCapture::PulseAudioCapture()
    {
    }

    PulseAudioCapture::~PulseAudioCapture()
    {
        Terminate();
    }

    bool PulseAudioCapture::Init(uint32_t sampleRate, uint32_t channels, NAudioFormat format,
                                  CaptureCallback callback)
    {
        if (m_Capturing.load())
        {
            std::cerr << "[PulseAudioCapture] Already capturing\n";
            return false;
        }

        if (!callback)
        {
            std::cerr << "[PulseAudioCapture] No callback provided\n";
            return false;
        }

        m_SampleRate = sampleRate;
        m_Channels = channels;
        m_Format = format;
        m_Callback = std::move(callback);
        m_FrameSamples = sampleRate * 20 / 1000;  // 20ms frame

        // Map NAudioFormat to PulseAudio sample format
        pa_sample_format_t paFormat;
        uint32_t bytesPerSample;
        switch (format)
        {
        case NAudioFormat::FLT:
            paFormat = PA_SAMPLE_FLOAT32LE;
            bytesPerSample = 4;
            break;
        case NAudioFormat::S16:
            paFormat = PA_SAMPLE_S16LE;
            bytesPerSample = 2;
            break;
        case NAudioFormat::S32:
            paFormat = PA_SAMPLE_S32LE;
            bytesPerSample = 4;
            break;
        default:
            std::cerr << "[PulseAudioCapture] Unsupported format: " << static_cast<int>(format) << "\n";
            return false;
        }

        // Allocate read buffer for one 20ms frame
        m_ReadBuffer.resize(m_FrameSamples * channels * bytesPerSample);

        // Configure PulseAudio sample spec
        pa_sample_spec spec = {};
        spec.format = paFormat;
        spec.rate = sampleRate;
        spec.channels = static_cast<uint8_t>(channels);

        // Buffer attributes: target 20ms latency
        pa_buffer_attr bufAttr = {};
        bufAttr.maxlength = static_cast<uint32_t>(m_ReadBuffer.size() * 4);
        bufAttr.fragsize = static_cast<uint32_t>(m_ReadBuffer.size());
        bufAttr.tlength = static_cast<uint32_t>(-1);
        bufAttr.prebuf = static_cast<uint32_t>(-1);
        bufAttr.minreq = static_cast<uint32_t>(-1);

        // Open PulseAudio recording stream on the default monitor source.
        // The ".monitor" suffix captures loopback audio from the default sink.
        // If no sink exists, PulseAudio will fail — run `modprobe snd-dummy` first.
        int paError = 0;
        m_PaSimple = pa_simple_new(
            nullptr,                    // Default server
            "NimbusStreamServer",       // Application name
            PA_STREAM_RECORD,           // Recording
            nullptr,                    // Default device (monitor of default sink)
            "Desktop Audio Capture",    // Stream description
            &spec,                      // Sample format
            nullptr,                    // Default channel map
            &bufAttr,                   // Buffer attributes
            &paError);

        if (!m_PaSimple)
        {
            std::cerr << "[PulseAudioCapture] pa_simple_new failed: "
                      << pa_strerror(paError) << "\n";
            return false;
        }

        // Start capture thread
        m_NextPts = 0;
        m_StopRequested.store(false);
        m_Capturing.store(true);
        m_Thread = std::thread(&PulseAudioCapture::CaptureThread, this);

        std::cerr << "[PulseAudioCapture] Capturing: " << sampleRate << " Hz, "
                  << channels << " ch, "
                  << (format == NAudioFormat::FLT ? "float32" : "s16")
                  << ", 20ms frames (" << m_FrameSamples << " samples)\n";
        return true;
    }

    void PulseAudioCapture::Terminate()
    {
        m_StopRequested.store(true);

        if (m_Thread.joinable())
        {
            m_Thread.join();
        }

        if (m_PaSimple)
        {
            pa_simple_free(m_PaSimple);
            m_PaSimple = nullptr;
        }

        m_Capturing.store(false);
        m_Callback = nullptr;
        m_ReadBuffer.clear();
    }

    void PulseAudioCapture::CaptureThread()
    {
        // Duration of one 20ms frame in 100ns units (AMF PTS convention)
        const int64_t frameDuration100ns = static_cast<int64_t>(m_FrameSamples) * 10000000LL
                                           / static_cast<int64_t>(m_SampleRate);

        while (!m_StopRequested.load())
        {
            int paError = 0;
            int ret = pa_simple_read(m_PaSimple, m_ReadBuffer.data(),
                                     m_ReadBuffer.size(), &paError);
            if (ret < 0)
            {
                if (!m_StopRequested.load())
                {
                    std::cerr << "[PulseAudioCapture] pa_simple_read failed: "
                              << pa_strerror(paError) << "\n";
                }
                break;
            }

            // Deliver captured PCM to the pipeline
            if (m_Callback)
            {
                m_Callback(m_ReadBuffer.data(), m_ReadBuffer.size(),
                           m_NextPts, frameDuration100ns);
            }

            // Deliver raw PCM to secondary callback (WebRTC audio track)
            if (m_SecondaryCallback)
            {
                m_SecondaryCallback(m_ReadBuffer.data(), m_ReadBuffer.size(),
                                    m_NextPts, frameDuration100ns);
            }

            m_NextPts += frameDuration100ns;
        }

        m_Capturing.store(false);
    }

} // namespace nsdk::audio

#endif

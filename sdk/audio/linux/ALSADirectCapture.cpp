/*
 * NimbusStream SDK — ALSA Direct Capture Implementation
 *
 * Zero-middleman audio capture: kernel snd-dummy → ALSA API → our process.
 * No PulseAudio daemon. No PipeWire daemon. No socket IPC.
 *
 * ALSA API reference: https://www.alsa-project.org/alsa-doc/alsa-lib/
 * Key functions verified against official ALSA examples:
 *   snd_pcm_open()           — open capture device
 *   snd_pcm_hw_params_*()    — configure hardware parameters
 *   snd_pcm_prepare()        — prepare device for I/O
 *   snd_pcm_readi()          — read interleaved frames (blocks until ready)
 *   snd_pcm_recover()        — recover from EPIPE (overrun) / ESTRPIPE (suspend)
 *   snd_pcm_drop()           — stop capture immediately
 *   snd_pcm_close()          — release device
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifndef _WIN32

#include "ALSADirectCapture.h"
#include "transports/transport-nimbus/NLog.h"

#include <chrono>
#include <cstring>

namespace
{
    static constexpr const char* LOG_TAG = "ALSADirectCapture";
}

namespace nsdk::audio
{
    ALSADirectCapture::ALSADirectCapture()
    {
        NLog::Info(LOG_TAG, "Created");
    }

    ALSADirectCapture::~ALSADirectCapture()
    {
        Terminate();
    }

    bool ALSADirectCapture::Init(
        uint32_t sampleRate, uint32_t channels, NAudioFormat format,
        CaptureCallback callback, const std::string& device)
    {
        if (m_Capturing.load())
        {
            NLog::Warning(LOG_TAG, "Already capturing — call Terminate() first");
            return false;
        }

        m_SampleRate = sampleRate;
        m_Channels = channels;
        m_Format = format;
        m_Callback = std::move(callback);
        m_DeviceName = device;
        m_NextPts = 0;

        // 20ms at 48kHz = 960 samples per channel (matches Opus frame size)
        m_FrameSamples = (m_SampleRate * 20) / 1000;

        // Determine ALSA format and bytes per sample
        snd_pcm_format_t alsaFormat;
        size_t bytesPerSample;
        switch (m_Format)
        {
        case NAudioFormat::FLT:
            alsaFormat = SND_PCM_FORMAT_FLOAT_LE;
            bytesPerSample = 4;
            break;
        case NAudioFormat::S16:
        default:
            alsaFormat = SND_PCM_FORMAT_S16_LE;
            bytesPerSample = 2;
            break;
        }

        m_FrameBytes = m_FrameSamples * m_Channels * bytesPerSample;
        m_ReadBuffer.resize(m_FrameBytes);

        // ── Open ALSA capture device ─────────────────────────────────────
        // Using plughw: for automatic format/rate conversion. snd-dummy
        // supports S16_LE natively; plughw converts to FLOAT_LE if needed.
        // SND_PCM_STREAM_CAPTURE = capture direction (recording).
        // 0 = blocking mode (snd_pcm_readi blocks until data available).
        int err = snd_pcm_open(&m_Handle, m_DeviceName.c_str(),
                               SND_PCM_STREAM_CAPTURE, 0);
        if (err < 0)
        {
            NLog::Error(LOG_TAG, "snd_pcm_open(%s) failed: %s",
                        m_DeviceName.c_str(), snd_strerror(err));
            return false;
        }

        // ── Configure hardware parameters ────────────────────────────────
        snd_pcm_hw_params_t* hwParams = nullptr;
        snd_pcm_hw_params_alloca(&hwParams);

        err = snd_pcm_hw_params_any(m_Handle, hwParams);
        if (err < 0)
        {
            NLog::Error(LOG_TAG, "snd_pcm_hw_params_any failed: %s", snd_strerror(err));
            snd_pcm_close(m_Handle);
            m_Handle = nullptr;
            return false;
        }

        // Interleaved read/write access (SND_PCM_ACCESS_RW_INTERLEAVED)
        err = snd_pcm_hw_params_set_access(m_Handle, hwParams,
                                            SND_PCM_ACCESS_RW_INTERLEAVED);
        if (err < 0)
        {
            NLog::Error(LOG_TAG, "set_access failed: %s", snd_strerror(err));
            snd_pcm_close(m_Handle);
            m_Handle = nullptr;
            return false;
        }

        // Set sample format
        err = snd_pcm_hw_params_set_format(m_Handle, hwParams, alsaFormat);
        if (err < 0)
        {
            NLog::Warning(LOG_TAG, "set_format(%d) failed: %s — trying S16_LE fallback",
                          alsaFormat, snd_strerror(err));
            // Fallback to S16_LE which snd-dummy always supports
            alsaFormat = SND_PCM_FORMAT_S16_LE;
            bytesPerSample = 2;
            m_Format = NAudioFormat::S16;
            m_FrameBytes = m_FrameSamples * m_Channels * bytesPerSample;
            m_ReadBuffer.resize(m_FrameBytes);
            err = snd_pcm_hw_params_set_format(m_Handle, hwParams, alsaFormat);
            if (err < 0)
            {
                NLog::Error(LOG_TAG, "set_format S16_LE fallback failed: %s",
                            snd_strerror(err));
                snd_pcm_close(m_Handle);
                m_Handle = nullptr;
                return false;
            }
        }

        // Set sample rate (use _near to accept closest supported rate)
        unsigned int actualRate = m_SampleRate;
        err = snd_pcm_hw_params_set_rate_near(m_Handle, hwParams, &actualRate, nullptr);
        if (err < 0)
        {
            NLog::Error(LOG_TAG, "set_rate_near(%u) failed: %s",
                        m_SampleRate, snd_strerror(err));
            snd_pcm_close(m_Handle);
            m_Handle = nullptr;
            return false;
        }
        if (actualRate != m_SampleRate)
        {
            NLog::Warning(LOG_TAG, "Requested %u Hz, got %u Hz", m_SampleRate, actualRate);
            m_SampleRate = actualRate;
            m_FrameSamples = (m_SampleRate * 20) / 1000;
            m_FrameBytes = m_FrameSamples * m_Channels * bytesPerSample;
            m_ReadBuffer.resize(m_FrameBytes);
        }

        // Set channel count
        err = snd_pcm_hw_params_set_channels(m_Handle, hwParams, m_Channels);
        if (err < 0)
        {
            NLog::Error(LOG_TAG, "set_channels(%u) failed: %s",
                        m_Channels, snd_strerror(err));
            snd_pcm_close(m_Handle);
            m_Handle = nullptr;
            return false;
        }

        // Set period size to 20ms (matches our read size and Opus frame)
        snd_pcm_uframes_t periodSize = m_FrameSamples;
        err = snd_pcm_hw_params_set_period_size_near(m_Handle, hwParams,
                                                      &periodSize, nullptr);
        if (err < 0)
        {
            NLog::Warning(LOG_TAG, "set_period_size_near failed: %s (non-fatal)",
                          snd_strerror(err));
        }

        // 4 periods = 80ms total buffer — enough headroom for scheduling jitter
        unsigned int periods = 4;
        err = snd_pcm_hw_params_set_periods_near(m_Handle, hwParams,
                                                  &periods, nullptr);
        if (err < 0)
        {
            NLog::Warning(LOG_TAG, "set_periods_near failed: %s (non-fatal)",
                          snd_strerror(err));
        }

        // Apply hardware parameters
        err = snd_pcm_hw_params(m_Handle, hwParams);
        if (err < 0)
        {
            NLog::Error(LOG_TAG, "snd_pcm_hw_params failed: %s", snd_strerror(err));
            snd_pcm_close(m_Handle);
            m_Handle = nullptr;
            return false;
        }

        // Prepare the device for capture
        err = snd_pcm_prepare(m_Handle);
        if (err < 0)
        {
            NLog::Error(LOG_TAG, "snd_pcm_prepare failed: %s", snd_strerror(err));
            snd_pcm_close(m_Handle);
            m_Handle = nullptr;
            return false;
        }

        NLog::Info(LOG_TAG, "Initialized: device=%s, %u Hz, %u ch, format=%s, "
                   "period=%u samples (%u ms), buffer=%u periods",
                   m_DeviceName.c_str(), m_SampleRate, m_Channels,
                   (m_Format == NAudioFormat::FLT) ? "FLOAT32" : "S16LE",
                   m_FrameSamples, (m_FrameSamples * 1000) / m_SampleRate, periods);

        // Start capture thread
        m_StopRequested.store(false);
        m_Thread = std::thread(&ALSADirectCapture::CaptureThread, this);

        return true;
    }

    void ALSADirectCapture::Terminate()
    {
        if (!m_Capturing.load() && !m_Handle)
            return;

        NLog::Info(LOG_TAG, "Terminating...");

        m_StopRequested.store(true);

        // Interrupt the blocking snd_pcm_readi by dropping the stream.
        // This causes snd_pcm_readi to return -ENODEV or -EBADFD,
        // which breaks the capture loop.
        if (m_Handle)
        {
            snd_pcm_drop(m_Handle);
        }

        if (m_Thread.joinable())
            m_Thread.join();

        if (m_Handle)
        {
            snd_pcm_close(m_Handle);
            m_Handle = nullptr;
        }

        m_Capturing.store(false);
        NLog::Info(LOG_TAG, "Terminated");
    }

    // -------------------------------------------------------------------------
    // CaptureThread — reads 20ms PCM frames from ALSA in a tight loop
    //
    // snd_pcm_readi() blocks until the requested number of frames are
    // available. With snd-dummy, the kernel timer generates silence at
    // the configured rate, so reads return at exactly 20ms intervals.
    //
    // For real sound cards with game audio, the capture device reads
    // whatever the games are outputting through ALSA.
    //
    // Error recovery: snd_pcm_recover() handles:
    //   -EPIPE    = overrun (capture buffer overflow — we read too slowly)
    //   -ESTRPIPE = device suspended (power management)
    // Both are recovered transparently per ALSA documentation.
    // -------------------------------------------------------------------------

    void ALSADirectCapture::CaptureThread()
    {
        m_Capturing.store(true);
        NLog::Info(LOG_TAG, "Capture thread started (device=%s)", m_DeviceName.c_str());

        while (!m_StopRequested.load())
        {
            // snd_pcm_readi: read interleaved frames
            // Blocks until m_FrameSamples frames are available.
            // Returns number of frames actually read, or negative error code.
            snd_pcm_sframes_t framesRead = snd_pcm_readi(
                m_Handle, m_ReadBuffer.data(), m_FrameSamples);

            if (framesRead < 0)
            {
                if (m_StopRequested.load())
                    break;

                // snd_pcm_recover: automatic recovery from EPIPE/ESTRPIPE
                // silent=1 means don't print to stderr (we log via NLog)
                int recovered = snd_pcm_recover(m_Handle,
                                                static_cast<int>(framesRead), 1);
                if (recovered < 0)
                {
                    if (m_StopRequested.load())
                        break;
                    NLog::Error(LOG_TAG, "snd_pcm_recover failed: %s — stopping capture",
                                snd_strerror(recovered));
                    break;
                }
                NLog::Warning(LOG_TAG, "ALSA recovered from: %s",
                              snd_strerror(static_cast<int>(framesRead)));
                continue;
            }

            if (framesRead == 0)
                continue;

            // Calculate actual data size for this read
            size_t bytesPerSample = (m_Format == NAudioFormat::FLT) ? 4 : 2;
            size_t dataSize = static_cast<size_t>(framesRead) * m_Channels * bytesPerSample;

            // Duration in 100ns units (AMD convention: 10,000,000 units = 1 second)
            int64_t duration = (static_cast<int64_t>(framesRead) * 10000000LL) / m_SampleRate;

            // Deliver to primary callback (AudioOutput → Opus encoder → transport)
            if (m_Callback)
            {
                m_Callback(m_ReadBuffer.data(), dataSize, m_NextPts, duration);
            }

            // Deliver to secondary callback (WebRTC raw PCM → OpusPassThroughSource)
            if (m_SecondaryCallback)
            {
                m_SecondaryCallback(m_ReadBuffer.data(), dataSize, m_NextPts, duration);
            }

            m_NextPts += duration;
        }

        m_Capturing.store(false);
        NLog::Info(LOG_TAG, "Capture thread stopped");
    }

} // namespace nsdk::audio

#endif

/*
 * NimbusStream SDK — WASAPI Loopback Capture (Windows Implementation)
 * AMD ref: AMFAudioCapture component internals (WASAPI on Windows)
 * Namespace: nsdk::audio
 *
 * Captures system audio output via WASAPI loopback on the default render
 * endpoint. Verified 1:1 against Microsoft Core Audio documentation:
 *   - Loopback Recording:  eRender endpoint + AUDCLNT_STREAMFLAGS_LOOPBACK
 *   - Capturing a Stream:  GetMixFormat -> Initialize(SHARED) -> GetBufferSize
 *                          -> GetService(IAudioCaptureClient) -> Start ->
 *                          loop { GetNextPacketSize / GetBuffer / ReleaseBuffer }
 *   https://learn.microsoft.com/en-us/windows/win32/coreaudio/loopback-recording
 *   https://learn.microsoft.com/en-us/windows/win32/coreaudio/capturing-a-stream
 *
 * The device shared-mode mix format is typically IEEE float 32-bit @ 48kHz
 * stereo (WAVE_FORMAT_EXTENSIBLE / KSDATAFORMAT_SUBTYPE_IEEE_FLOAT). We
 * convert each captured packet to the requested output format and channel
 * count, then emit fixed 20ms frames (matching the Opus encoder frame size)
 * via the callback — identical delivery contract to PulseAudioCapture.
 *
 * Requires: ole32.lib, avrt.lib
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef _WIN32

#include "WASAPILoopbackCapture.h"
#include "transports/transport-nimbus/NLog.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <avrt.h>
#include <mmreg.h>
#include <ksmedia.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <string>
#include <vector>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "avrt.lib")

namespace
{
    static constexpr const char* LOG_TAG = "WASAPILoopbackCapture";

    // REFERENCE_TIME units per second (100ns units), per Microsoft docs.
    static constexpr int64_t REFTIMES_PER_SEC = 10000000LL;

    // Requested shared-mode buffer duration: 200ms (gives headroom; actual
    // packet pacing is poll-driven). Per "Capturing a Stream" the engine
    // allocates at least this much.
    static constexpr int64_t REQUESTED_BUFFER_DURATION = 2 * REFTIMES_PER_SEC / 10; // 200ms

    template <typename T>
    inline void SafeRelease(T*& p)
    {
        if (p != nullptr)
        {
            p->Release();
            p = nullptr;
        }
    }

    // True when the default console render endpoint is no longer `current`. The
    // old endpoint stays valid after a default-device change, so WASAPI reports
    // no error: applications move to the new device and loopback on the old one
    // delivers only our own silence.
    bool DefaultRenderChanged(IMMDeviceEnumerator* enumerator, IMMDevice* current)
    {
        if (enumerator == nullptr || current == nullptr) return false;

        IMMDevice* def = nullptr;
        if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &def)) || def == nullptr)
        {
            return false;
        }

        LPWSTR defaultId = nullptr;
        LPWSTR currentId = nullptr;
        const bool changed = SUCCEEDED(def->GetId(&defaultId)) &&
                             SUCCEEDED(current->GetId(&currentId)) &&
                             std::wcscmp(defaultId, currentId) != 0;
        CoTaskMemFree(defaultId);
        CoTaskMemFree(currentId);
        def->Release();
        return changed;
    }
}

namespace nsdk::audio
{
    // =========================================================================
    // Opaque COM/WASAPI state
    // =========================================================================

    struct WASAPILoopbackCapture::WASAPIState
    {
        IMMDeviceEnumerator*    enumerator      = nullptr;
        IMMDevice*              device          = nullptr;
        IAudioClient*           audioClient     = nullptr;
        IAudioCaptureClient*    captureClient   = nullptr;
        WAVEFORMATEX*           mixFormat       = nullptr;   // CoTaskMemAlloc'd
        bool                    comInitialized  = false;

        // Silence render stream on the same endpoint, which keeps the audio
        // engine clocking so loopback capture never goes dry (see
        // StartSilenceRender).
        IAudioClient*           renderClient    = nullptr;
        IAudioRenderClient*     renderService   = nullptr;
        UINT32                  renderBufferFrames = 0;

        // Device mix format (parsed from mixFormat)
        uint32_t                deviceRate      = 48000;
        uint32_t                deviceChannels  = 2;
        uint32_t                deviceBytesPerSample = 4;    // per channel
        bool                    deviceIsFloat   = true;      // IEEE float vs PCM int
        uint32_t                deviceChannelMask = 0;       // WAVEFORMATEXTENSIBLE

        // Conversion flags for Initialize. Non-zero only when mixFormat
        // was rewritten and Windows has to convert to/from the engine format.
        DWORD                   streamFlags     = 0;
    };

    // =========================================================================
    // Construction / Destruction
    // =========================================================================

    WASAPILoopbackCapture::WASAPILoopbackCapture() = default;

    WASAPILoopbackCapture::~WASAPILoopbackCapture()
    {
        Terminate();
    }

    void WASAPILoopbackCapture::SetSecondaryCallback(CaptureCallback callback)
    {
        std::lock_guard<std::mutex> lock(m_CallbackMutex);
        m_SecondaryCallback = std::move(callback);
    }

    // =========================================================================
    // Init — open WASAPI loopback on the default render endpoint
    //
    // Per Microsoft "Loopback Recording": start from the Capturing-a-Stream
    // example and (a) request eRender (not eCapture) and (b) pass
    // AUDCLNT_STREAMFLAGS_LOOPBACK to Initialize.
    // =========================================================================

    bool WASAPILoopbackCapture::Init(uint32_t sampleRate, uint32_t channels,
                                     NAudioFormat format, CaptureCallback callback,
                                     CaptureCallback secondaryCallback)
    {
        if (m_Capturing.load())
        {
            NLog::Warning(LOG_TAG, "Already capturing");
            return false;
        }
        if (!callback)
        {
            NLog::Error(LOG_TAG, "No callback provided");
            return false;
        }

        m_SampleRate = sampleRate;
        m_Channels   = channels;
        m_Format     = format;
        {
            std::lock_guard<std::mutex> lock(m_CallbackMutex);
            // Publish both consumers before m_Thread starts. The former
            // Init(...); SetSecondaryCallback(...) sequence was a data race:
            // CaptureThread could read the std::function while the owner wrote
            // it, permanently losing WebRTC's only raw PCM feed.
            m_Callback = std::move(callback);
            m_SecondaryCallback = std::move(secondaryCallback);
        }

        switch (format)
        {
        case NAudioFormat::FLT: m_OutBytesPerSample = 4; break;
        case NAudioFormat::S16: m_OutBytesPerSample = 2; break;
        case NAudioFormat::S32: m_OutBytesPerSample = 4; break;
        default:
            NLog::Error(LOG_TAG, "Unsupported output format: %d", static_cast<int>(format));
            return false;
        }

        m_State = std::make_unique<WASAPIState>();

        // ── COM init (this thread) ────────────────────────────────────────
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        // S_FALSE means COM was already initialized on this thread — still OK.
        if (SUCCEEDED(hr) || hr == S_FALSE)
        {
            // Every successful call, S_FALSE included, needs a CoUninitialize.
            m_State->comInitialized = true;
        }
        else
        {
            NLog::Error(LOG_TAG, "CoInitializeEx failed: hr=0x%08lx", static_cast<unsigned long>(hr));
            m_State.reset();
            return false;
        }

        if (!EnsureEnumerator() || !AcquireEndpoint())
        {
            // Not fatal: the capture thread already owns endpoint recovery, and
            // failing here would take video down along with the audio.
            NLog::Error(LOG_TAG,
                "No usable render endpoint yet; capture thread will keep retrying");
            ReleaseEndpoint();
        }

        // Start capture thread (the read loop and any endpoint recovery run on it).
        m_StopRequested.store(false);
        m_Capturing.store(true);
        m_Thread = std::thread(&WASAPILoopbackCapture::CaptureThread, this);
        return true;
    }

    // =========================================================================
    // EnsureEnumerator / AcquireEndpoint / ReleaseEndpoint
    //
    // Split out of Init so the capture thread can re-run the acquisition
    // sequence after AUDCLNT_E_DEVICE_INVALIDATED. Microsoft's documented
    // recovery for an application that follows the default device is exactly
    // this sequence -- "Recovering from an Invalid-Device Error":
    //   1. Release the IAudioClient interface and any other WASAPI interfaces
    //      that it has acquired on the device.
    //   2. Call IMMDeviceEnumerator::GetDefaultAudioEndpoint to get the current
    //      default audio device.
    //   3. Attempt to activate IAudioClient on the default audio device.
    //   https://learn.microsoft.com/en-us/windows/win32/coreaudio/recovering-from-an-invalid-device-error
    // The mix format is re-read every time, because a stream-format change on
    // the default endpoint is one of the documented causes of the error.
    // =========================================================================
    bool WASAPILoopbackCapture::EnsureEnumerator()
    {
        if (m_State->enumerator != nullptr)
        {
            return true;
        }

        const HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                            __uuidof(IMMDeviceEnumerator),
                                            reinterpret_cast<void**>(&m_State->enumerator));
        if (FAILED(hr))
        {
            NLog::Error(LOG_TAG, "CoCreateInstance(MMDeviceEnumerator) failed: hr=0x%08lx",
                        static_cast<unsigned long>(hr));
            m_State->enumerator = nullptr;
            return false;
        }
        return true;
    }

    void WASAPILoopbackCapture::ReleaseEndpoint()
    {
        if (!m_State) return;

        if (m_State->renderClient != nullptr)
        {
            m_State->renderClient->Stop();
        }
        SafeRelease(m_State->renderService);
        SafeRelease(m_State->renderClient);
        m_State->renderBufferFrames = 0;

        if (m_State->audioClient != nullptr)
        {
            m_State->audioClient->Stop();
        }
        SafeRelease(m_State->captureClient);
        SafeRelease(m_State->audioClient);
        SafeRelease(m_State->device);
        if (m_State->mixFormat != nullptr)
        {
            CoTaskMemFree(m_State->mixFormat);
            m_State->mixFormat = nullptr;
        }
    }

    // =========================================================================
    // StartSilenceRender / PumpRenderSilence
    //
    // See the header for why a silent render stream is required for continuous
    // loopback capture. Flow is the documented render sequence from "Rendering a
    // Stream": Activate -> Initialize(SHARED) -> GetBufferSize -> GetService
    // (IAudioRenderClient) -> pre-roll the buffer -> Start, then top the buffer
    // up from the capture poll loop.
    //
    // Every write uses AUDCLNT_BUFFERFLAGS_SILENT, which tells the engine to
    // treat the buffer as silence, so no zero-filling is needed.
    // =========================================================================
    bool WASAPILoopbackCapture::StartSilenceRender()
    {
        if (!m_State || m_State->device == nullptr || m_State->mixFormat == nullptr)
        {
            return false;
        }

        HRESULT hr = m_State->device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                               reinterpret_cast<void**>(&m_State->renderClient));
        if (FAILED(hr))
        {
            NLog::Warning(LOG_TAG, "Silence render Activate failed: hr=0x%08lx",
                          static_cast<unsigned long>(hr));
            return false;
        }

        // Same format as the capture side, so it needs the same conversion flag.
        // SRC_DEFAULT_QUALITY is documented as not meant for pumping silence.
        hr = m_State->renderClient->Initialize(
                AUDCLNT_SHAREMODE_SHARED,
                m_State->streamFlags & ~static_cast<DWORD>(AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY),
                REQUESTED_BUFFER_DURATION,
                0,
                m_State->mixFormat,
                nullptr);
        if (FAILED(hr))
        {
            NLog::Warning(LOG_TAG, "Silence render Initialize failed: hr=0x%08lx",
                          static_cast<unsigned long>(hr));
            return false;
        }

        hr = m_State->renderClient->GetBufferSize(&m_State->renderBufferFrames);
        if (FAILED(hr) || m_State->renderBufferFrames == 0)
        {
            NLog::Warning(LOG_TAG, "Silence render GetBufferSize failed: hr=0x%08lx",
                          static_cast<unsigned long>(hr));
            return false;
        }

        hr = m_State->renderClient->GetService(__uuidof(IAudioRenderClient),
                                               reinterpret_cast<void**>(&m_State->renderService));
        if (FAILED(hr))
        {
            NLog::Warning(LOG_TAG, "Silence render GetService failed: hr=0x%08lx",
                          static_cast<unsigned long>(hr));
            return false;
        }

        // Pre-roll the whole buffer before Start so the engine never sees an
        // underrun on the first period.
        BYTE* buffer = nullptr;
        hr = m_State->renderService->GetBuffer(m_State->renderBufferFrames, &buffer);
        if (SUCCEEDED(hr))
        {
            m_State->renderService->ReleaseBuffer(m_State->renderBufferFrames,
                                                  AUDCLNT_BUFFERFLAGS_SILENT);
        }

        hr = m_State->renderClient->Start();
        if (FAILED(hr))
        {
            NLog::Warning(LOG_TAG, "Silence render Start failed: hr=0x%08lx",
                          static_cast<unsigned long>(hr));
            return false;
        }

        NLog::Info(LOG_TAG,
            "Silence render stream started (%u frame buffer) — loopback capture stays continuous while the guest is silent",
            m_State->renderBufferFrames);
        return true;
    }

    void WASAPILoopbackCapture::PumpRenderSilence()
    {
        if (!m_State || m_State->renderClient == nullptr || m_State->renderService == nullptr)
        {
            return;
        }

        UINT32 padding = 0;
        if (FAILED(m_State->renderClient->GetCurrentPadding(&padding)) ||
            m_State->renderBufferFrames <= padding)
        {
            // A failure here is reported by the capture path as endpoint loss;
            // there is nothing useful to do differently from the render side.
            return;
        }

        const UINT32 available = m_State->renderBufferFrames - padding;
        BYTE* buffer = nullptr;
        if (SUCCEEDED(m_State->renderService->GetBuffer(available, &buffer)))
        {
            m_State->renderService->ReleaseBuffer(available, AUDCLNT_BUFFERFLAGS_SILENT);
        }
    }

    bool WASAPILoopbackCapture::AcquireEndpoint()
    {
        if (!m_State || m_State->enumerator == nullptr)
        {
            return false;
        }

        // ── Default RENDER endpoint (eRender = loopback source) ───────────
        HRESULT hr = m_State->enumerator->GetDefaultAudioEndpoint(
                        eRender, eConsole, &m_State->device);
        if (FAILED(hr))
        {
            NLog::Error(LOG_TAG, "GetDefaultAudioEndpoint(eRender) failed: hr=0x%08lx",
                        static_cast<unsigned long>(hr));
            return false;
        }

        // ── Activate IAudioClient ────────────────────────────────────────
        hr = m_State->device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                       reinterpret_cast<void**>(&m_State->audioClient));
        if (FAILED(hr))
        {
            NLog::Error(LOG_TAG, "IMMDevice::Activate(IAudioClient) failed: hr=0x%08lx",
                        static_cast<unsigned long>(hr));
            return false;
        }

        // ── Mix format (shared mode requires the engine's mix format) ─────
        hr = m_State->audioClient->GetMixFormat(&m_State->mixFormat);
        if (FAILED(hr) || m_State->mixFormat == nullptr)
        {
            NLog::Error(LOG_TAG, "GetMixFormat failed: hr=0x%08lx", static_cast<unsigned long>(hr));
            return false;
        }

        // Parse the device mix format. Shared-mode loopback is almost always
        // WAVE_FORMAT_EXTENSIBLE with KSDATAFORMAT_SUBTYPE_IEEE_FLOAT.
        const WAVEFORMATEX* wfx = m_State->mixFormat;
        m_State->deviceRate          = wfx->nSamplesPerSec;
        m_State->deviceChannels      = wfx->nChannels;
        m_State->deviceBytesPerSample = wfx->wBitsPerSample / 8;
        m_State->deviceChannelMask   = 0;

        if (wfx->wFormatTag == WAVE_FORMAT_IEEE_FLOAT)
        {
            m_State->deviceIsFloat = true;
        }
        else if (wfx->wFormatTag == WAVE_FORMAT_PCM)
        {
            m_State->deviceIsFloat = false;
        }
        else if (wfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE)
        {
            const WAVEFORMATEXTENSIBLE* wfex =
                reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(wfx);
            m_State->deviceIsFloat =
                (wfex->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT);
            m_State->deviceChannelMask = wfex->dwChannelMask;
        }
        else
        {
            NLog::Warning(LOG_TAG, "Unexpected mix format tag %u; assuming float",
                          static_cast<unsigned>(wfx->wFormatTag));
            m_State->deviceIsFloat = true;
        }

        // The capture loop decodes float32, S16 and S32 and does not resample.
        // For anything else request float32 at the output rate and let Windows
        // convert (AUTOCONVERTPCM). Channel count and mask are left alone so the
        // downmix below still applies.
        const uint32_t bytesPerSample = m_State->deviceBytesPerSample;
        const bool decodable = m_State->deviceIsFloat
            ? (bytesPerSample == 4)
            : (bytesPerSample == 2 || bytesPerSample == 4);
        m_State->streamFlags = 0;
        if (!decodable || m_State->deviceRate != m_SampleRate)
        {
            NLog::Info(LOG_TAG, "Endpoint mix format %u Hz %u-bit %s; converting to %u Hz float32",
                       m_State->deviceRate, bytesPerSample * 8,
                       m_State->deviceIsFloat ? "float" : "int", m_SampleRate);

            WAVEFORMATEX* fmt = m_State->mixFormat;
            fmt->nSamplesPerSec  = m_SampleRate;
            fmt->wBitsPerSample  = 32;
            fmt->nBlockAlign     = static_cast<WORD>(fmt->nChannels * 4);
            fmt->nAvgBytesPerSec = fmt->nSamplesPerSec * fmt->nBlockAlign;
            if (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE)
            {
                WAVEFORMATEXTENSIBLE* ext = reinterpret_cast<WAVEFORMATEXTENSIBLE*>(fmt);
                ext->SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
                ext->Samples.wValidBitsPerSample = 32;
            }
            else
            {
                fmt->wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
                fmt->cbSize = 0;
            }

            m_State->deviceRate           = m_SampleRate;
            m_State->deviceBytesPerSample = 4;
            m_State->deviceIsFloat        = true;
            m_State->streamFlags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                   AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        }

        BuildDownmixMatrix(m_State->deviceChannels, m_State->deviceChannelMask);

        // ── Initialize in SHARED mode with LOOPBACK flag ──────────────────
        // Per Microsoft "Loopback Recording": StreamFlags = AUDCLNT_STREAMFLAGS_LOOPBACK.
        hr = m_State->audioClient->Initialize(
                AUDCLNT_SHAREMODE_SHARED,
                AUDCLNT_STREAMFLAGS_LOOPBACK | m_State->streamFlags,
                REQUESTED_BUFFER_DURATION,
                0,                  // periodicity must be 0 in shared mode
                m_State->mixFormat,
                nullptr);
        if (FAILED(hr))
        {
            NLog::Error(LOG_TAG, "IAudioClient::Initialize(LOOPBACK) failed: hr=0x%08lx",
                        static_cast<unsigned long>(hr));
            return false;
        }

        // ── Capture service ──────────────────────────────────────────────
        hr = m_State->audioClient->GetService(__uuidof(IAudioCaptureClient),
                                              reinterpret_cast<void**>(&m_State->captureClient));
        if (FAILED(hr))
        {
            NLog::Error(LOG_TAG, "GetService(IAudioCaptureClient) failed: hr=0x%08lx",
                        static_cast<unsigned long>(hr));
            return false;
        }

        hr = m_State->audioClient->Start();
        if (FAILED(hr))
        {
            NLog::Error(LOG_TAG, "IAudioClient::Start failed: hr=0x%08lx",
                        static_cast<unsigned long>(hr));
            return false;
        }

        // Deliberately not fatal: without it, capture only produces data while
        // some other application happens to be rendering.
        if (!StartSilenceRender())
        {
            NLog::Warning(LOG_TAG,
                "Silence render stream unavailable — loopback capture will stall whenever the guest is silent");
        }

        NLog::Info(LOG_TAG, "WASAPI loopback: device %u Hz %u ch %s -> out %u Hz %u ch",
                   m_State->deviceRate, m_State->deviceChannels,
                   m_State->deviceIsFloat ? "float" : "int",
                   m_SampleRate, m_Channels);
        return true;
    }

    // =========================================================================
    // BuildDownmixMatrix
    //
    // Produces the m_Channels x deviceChannels gain matrix used to fold the
    // endpoint mix format into the negotiated output layout.
    //
    // Channel ORDER: WAVEFORMATEXTENSIBLE interleaves channels in ascending
    // SPEAKER_* bit order, so the n-th set bit of dwChannelMask is interleaved
    // channel n. Verified against Microsoft "Extensible Wave-Format Descriptors"
    // and KSPROPERTY_AUDIO_CHANNEL_CONFIG:
    //   https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/extensible-wave-format-descriptors
    //
    // Channel GAINS: ITU-R BS.775-3 stereo downmix, i.e.
    //   Lo = L + (1/sqrt(2)) * C + (1/sqrt(2)) * Ls
    //   Ro = R + (1/sqrt(2)) * C + (1/sqrt(2)) * Rs
    // LFE is excluded, which is the standard consumer downmix: it is a
    // band-limited effects channel with no dialogue or music content, and
    // summing it into a two-channel mix only consumes headroom.
    //
    // Coefficient sums above unity would clip a full-scale surround mix, so
    // each output row is scaled by 1/sum whenever the sum exceeds 1. Stereo and
    // mono endpoints have row sums of exactly 1, so the common case is an
    // unattenuated, bit-exact copy and the scaling never costs level there.
    // =========================================================================
    void WASAPILoopbackCapture::BuildDownmixMatrix(uint32_t deviceChannels,
                                                   uint32_t channelMask)
    {
        m_DownmixMatrix.assign(static_cast<size_t>(m_Channels) * deviceChannels, 0.0f);
        if (deviceChannels == 0 || m_Channels == 0)
        {
            return;
        }

        // -3 dB, the BS.775 coefficient for centre and surround contributions.
        static constexpr float kMinus3dB = 0.70710678f;

        // A non-extensible mix format carries no mask. Infer the standard
        // Windows layout for the reported channel count (ksmedia.h
        // KSAUDIO_SPEAKER_* definitions) so surround endpoints still fold
        // correctly instead of falling back to positional guessing.
        if (channelMask == 0)
        {
            switch (deviceChannels)
            {
            case 1:  channelMask = SPEAKER_FRONT_CENTER; break;
            case 2:  channelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT; break;
            case 3:  channelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT
                                 | SPEAKER_LOW_FREQUENCY; break;
            case 4:  channelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT
                                 | SPEAKER_BACK_LEFT  | SPEAKER_BACK_RIGHT; break;
            case 5:  channelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT
                                 | SPEAKER_FRONT_CENTER
                                 | SPEAKER_BACK_LEFT  | SPEAKER_BACK_RIGHT; break;
            case 6:  channelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT
                                 | SPEAKER_FRONT_CENTER | SPEAKER_LOW_FREQUENCY
                                 | SPEAKER_BACK_LEFT  | SPEAKER_BACK_RIGHT; break;
            case 8:  channelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT
                                 | SPEAKER_FRONT_CENTER | SPEAKER_LOW_FREQUENCY
                                 | SPEAKER_BACK_LEFT  | SPEAKER_BACK_RIGHT
                                 | SPEAKER_SIDE_LEFT  | SPEAKER_SIDE_RIGHT; break;
            default: break; // handled by the unmasked fallback below
            }
        }

        // Resolve the interleaved index of every speaker position present.
        std::vector<uint32_t> positions;
        positions.reserve(deviceChannels);
        for (uint32_t bit = 0; bit < 32 && positions.size() < deviceChannels; ++bit)
        {
            const uint32_t position = (1u << bit);
            if ((channelMask & position) != 0)
            {
                positions.push_back(position);
            }
        }

        if (positions.size() != deviceChannels)
        {
            // The mask does not describe every interleaved channel (a driver
            // reporting an unknown or ambiguous layout). Spread channels
            // alternately across the output rows at equal power rather than
            // dropping the ones with no position, so no content is lost.
            NLog::Warning(LOG_TAG,
                "Channel mask 0x%08x describes %zu of %u channels; using equal-power spread",
                channelMask, positions.size(), deviceChannels);

            for (uint32_t src = 0; src < deviceChannels; ++src)
            {
                const uint32_t outCh = src % m_Channels;
                m_DownmixMatrix[static_cast<size_t>(outCh) * deviceChannels + src] = 1.0f;
            }
        }
        else
        {
            // A source with a centre channel but no front L/R is genuinely mono:
            // it carries the whole programme, so it must not be attenuated the
            // way an added centre channel is.
            const bool hasFrontPair =
                (channelMask & (SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT)) != 0;
            const float centreGain = hasFrontPair ? kMinus3dB : 1.0f;

            for (uint32_t src = 0; src < deviceChannels; ++src)
            {
                float toLeft  = 0.0f;
                float toRight = 0.0f;

                switch (positions[src])
                {
                case SPEAKER_FRONT_LEFT:            toLeft = 1.0f;                            break;
                case SPEAKER_FRONT_RIGHT:                            toRight = 1.0f;          break;
                case SPEAKER_FRONT_CENTER:          toLeft = centreGain; toRight = centreGain; break;
                case SPEAKER_LOW_FREQUENCY:         /* excluded, see header comment */        break;
                case SPEAKER_BACK_LEFT:             toLeft = kMinus3dB;                       break;
                case SPEAKER_BACK_RIGHT:                             toRight = kMinus3dB;     break;
                case SPEAKER_FRONT_LEFT_OF_CENTER:  toLeft = kMinus3dB;                       break;
                case SPEAKER_FRONT_RIGHT_OF_CENTER:                  toRight = kMinus3dB;     break;
                case SPEAKER_BACK_CENTER:           toLeft = 0.5f;      toRight = 0.5f;       break;
                case SPEAKER_SIDE_LEFT:             toLeft = kMinus3dB;                       break;
                case SPEAKER_SIDE_RIGHT:                             toRight = kMinus3dB;     break;
                case SPEAKER_TOP_CENTER:            toLeft = 0.5f;      toRight = 0.5f;       break;
                case SPEAKER_TOP_FRONT_LEFT:        toLeft = kMinus3dB;                       break;
                case SPEAKER_TOP_FRONT_RIGHT:                        toRight = kMinus3dB;     break;
                case SPEAKER_TOP_FRONT_CENTER:      toLeft = 0.5f;      toRight = 0.5f;       break;
                case SPEAKER_TOP_BACK_LEFT:         toLeft = 0.5f;                            break;
                case SPEAKER_TOP_BACK_RIGHT:                         toRight = 0.5f;          break;
                case SPEAKER_TOP_BACK_CENTER:       toLeft = 0.35355339f; toRight = 0.35355339f; break;
                default:                            toLeft = kMinus3dB; toRight = kMinus3dB;  break;
                }

                if (m_Channels == 1)
                {
                    // Fold to a single channel at equal power.
                    m_DownmixMatrix[src] = (toLeft + toRight) * kMinus3dB;
                }
                else
                {
                    m_DownmixMatrix[src] = toLeft;
                    m_DownmixMatrix[static_cast<size_t>(deviceChannels) + src] = toRight;

                    // Output layouts wider than stereo are not upmixed: rows
                    // beyond the front pair stay silent rather than duplicating
                    // content into phantom speakers.
                }
            }
        }

        // Clip protection: normalise any output row whose gains sum above unity.
        std::string summary;
        for (uint32_t outCh = 0; outCh < m_Channels; ++outCh)
        {
            float* row = m_DownmixMatrix.data() + static_cast<size_t>(outCh) * deviceChannels;
            float sum = 0.0f;
            for (uint32_t src = 0; src < deviceChannels; ++src)
            {
                sum += std::fabs(row[src]);
            }
            if (sum > 1.0f)
            {
                for (uint32_t src = 0; src < deviceChannels; ++src)
                {
                    row[src] /= sum;
                }
            }

            char buf[256];
            int written = std::snprintf(buf, sizeof(buf), "  out[%u] =", outCh);
            for (uint32_t src = 0; src < deviceChannels && written > 0 &&
                                   written < static_cast<int>(sizeof(buf)); ++src)
            {
                written += std::snprintf(buf + written, sizeof(buf) - written,
                                         " %.4f", row[src]);
            }
            summary += buf;
        }

        NLog::Info(LOG_TAG,
            "Downmix matrix built: %u device ch (mask 0x%08x) -> %u out ch;%s",
            deviceChannels, channelMask, m_Channels, summary.c_str());
    }

    // =========================================================================
    // Terminate — stop thread, release WASAPI + COM
    // =========================================================================

    void WASAPILoopbackCapture::Terminate()
    {
        m_StopRequested.store(true);
        if (m_Thread.joinable())
        {
            m_Thread.join();
        }

        if (m_State)
        {
            ReleaseEndpoint();
            SafeRelease(m_State->enumerator);
            if (m_State->comInitialized)
            {
                CoUninitialize();
                m_State->comInitialized = false;
            }
            m_State.reset();
        }

        m_Capturing.store(false);
        {
            std::lock_guard<std::mutex> lock(m_CallbackMutex);
            m_Callback = nullptr;
            m_SecondaryCallback = nullptr;
        }
    }

    // =========================================================================
    // CaptureThread — main capture loop (verified flow from "Capturing a Stream")
    // wrapped in the endpoint-recovery loop from "Recovering from an
    // Invalid-Device Error".
    //
    //   while (!stop) {
    //       if (endpoint lost) { ReleaseEndpoint(); AcquireEndpoint(); }
    //       while (!stop && endpoint live) {
    //           Sleep(halfBufferDuration);
    //           GetNextPacketSize(&packetLen);
    //           while (packetLen != 0) {
    //               GetBuffer(&data, &numFrames, &flags, ...);
    //               [mix + emit 20ms frames]
    //               ReleaseBuffer(numFrames);
    //               GetNextPacketSize(&packetLen);
    //           }
    //       }
    //   }
    // =========================================================================

    void WASAPILoopbackCapture::CaptureThread()
    {
        // COM must be initialized on the thread that calls WASAPI methods.
        HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool threadComInit = SUCCEEDED(hrCom);

        // Raise thread priority via MMCSS "Pro Audio" for low-latency capture.
        DWORD mmcssTaskIndex = 0;
        HANDLE mmcssHandle = AvSetMmThreadCharacteristicsW(L"Pro Audio", &mmcssTaskIndex);

        // Output frame sizing: 20ms at the OUTPUT sample rate. Deliberately
        // independent of the endpoint format so it survives a device change.
        const uint32_t outFrameSamples = m_SampleRate * 20 / 1000; // per channel
        const uint32_t outFrameBytes   = outFrameSamples * m_Channels * m_OutBytesPerSample;
        const int64_t  frameDuration100ns =
            static_cast<int64_t>(outFrameSamples) * REFTIMES_PER_SEC / static_cast<int64_t>(m_SampleRate);

        // Accumulator for partial frames (output bytes).
        std::vector<uint8_t> accum;
        accum.reserve(static_cast<size_t>(outFrameBytes) * 2);

        // Scratch holding one deinterleaved source frame.
        std::vector<float> srcFrame;

        // PTS counts delivered output frames, so it stays monotonic across an
        // endpoint change; the encoder downstream must never see time go back.
        int64_t nextPts = 0;
        uint64_t deliveredFrames = 0;

        HRESULT hr = S_OK;

        // Init normally acquired and started the first endpoint; if it could not,
        // captureClient is null and the outer loop below acquires it. That loop
        // owns re-acquisition from there on.
        bool endpointLive = (m_State->captureClient != nullptr);
        unsigned acquireFailures = 0;

        // Time of the last successful re-acquisition, used to pace an endpoint
        // that activates fine but fails again immediately.
        ULONGLONG lastAcquireMs = 0;

        // An endpoint is "lost" when Windows has torn the stream down under us.
        // Both codes require the full release/re-acquire sequence: the first is
        // the documented invalid-device error, the second means the Windows
        // audio service itself stopped (also listed as a disconnect reason in
        // "Recovering from an Invalid-Device Error").
        const auto endpointLost = [](HRESULT status) {
            return status == AUDCLNT_E_DEVICE_INVALIDATED ||
                   status == AUDCLNT_E_SERVICE_NOT_RUNNING;
        };

        // Outer loop: endpoint lifecycle. Previously a single failed
        // GetNextPacketSize/GetBuffer broke straight out of the capture loop and
        // the thread exited for the life of the process -- every WebRTC session
        // created afterwards got an audio track that carried no RTP at all,
        // because nothing ever fed PushAudioPCM again. Capture must instead
        // outlive any single endpoint.
        while (!m_StopRequested.load())
        {
            if (!endpointLive)
            {
                ReleaseEndpoint();
                // A partial output frame assembled from the dead endpoint would
                // splice two unrelated streams together.
                accum.clear();

                if (lastAcquireMs != 0 && GetTickCount64() - lastAcquireMs < 1000)
                {
                    Sleep(250);
                }

                if (!EnsureEnumerator() || !AcquireEndpoint())
                {
                    // Drop everything, including the enumerator: a Windows audio
                    // service restart invalidates that too, and a stale one would
                    // keep handing back the same dead endpoint.
                    ReleaseEndpoint();
                    SafeRelease(m_State->enumerator);

                    ++acquireFailures;
                    const DWORD backoffMs =
                        static_cast<DWORD>(std::min<unsigned>(2000u, 100u * acquireFailures));
                    NLog::Warning(LOG_TAG,
                        "Endpoint re-acquire failed (attempt %u); retrying in %lu ms",
                        acquireFailures, static_cast<unsigned long>(backoffMs));
                    Sleep(backoffMs);
                    continue;
                }

                NLog::Info(LOG_TAG,
                    "WASAPI loopback endpoint re-acquired after %u failed attempt(s)",
                    acquireFailures);
                acquireFailures = 0;
                lastAcquireMs = GetTickCount64();
                endpointLive = true;
            }

            // Per-endpoint parameters. Re-read on every acquisition because a
            // mix-format change is one of the documented invalidation causes.
            IAudioClient*        audioClient   = m_State->audioClient;
            IAudioCaptureClient* captureClient = m_State->captureClient;
            const uint32_t deviceCh    = m_State->deviceChannels;
            const uint32_t deviceBps   = m_State->deviceBytesPerSample; // per channel
            const bool     deviceFloat = m_State->deviceIsFloat;

            if (m_DownmixMatrix.size() != static_cast<size_t>(m_Channels) * deviceCh)
            {
                NLog::Warning(LOG_TAG,
                    "Downmix matrix is %zu entries, expected %u x %u; rebuilding",
                    m_DownmixMatrix.size(), m_Channels, deviceCh);
                BuildDownmixMatrix(deviceCh, m_State->deviceChannelMask);
            }
            const float* const mixMatrix = m_DownmixMatrix.data();

            // Half-buffer sleep, derived from this endpoint's allocated buffer and
            // capped at 10 ms: half of the 200 ms buffer would deliver five 20 ms
            // frames per wake-up, i.e. audio in 100 ms bursts.
            UINT32 bufferFrameCount = 0;
            if (audioClient != nullptr)
            {
                audioClient->GetBufferSize(&bufferFrameCount);
            }
            DWORD sleepMs = 10;
            if (bufferFrameCount > 0 && m_State->deviceRate > 0)
            {
                sleepMs = static_cast<DWORD>(
                    (1000ULL * bufferFrameCount) / (2ULL * m_State->deviceRate));
                sleepMs = std::clamp<DWORD>(sleepMs, 1, 10);
            }

            // Consecutive failures that are not recognised device-loss codes.
            // Re-acquiring after a run of them keeps a persistent unknown fault
            // from either spinning silently or flooding the log.
            unsigned unknownErrors = 0;
            static constexpr unsigned kUnknownErrorLimit = 50;

            // Consecutive GetBuffer failures. Counted separately because
            // GetNextPacketSize keeps succeeding while GetBuffer is stuck.
            unsigned ioErrors = 0;
            static constexpr unsigned kIoErrorLimit = 5;

            ULONGLONG nextDefaultCheckMs = GetTickCount64() + 1000;

            // Scratch buffer for one converted source packet.
            std::vector<uint8_t> converted;

            while (!m_StopRequested.load() && endpointLive)
            {
                Sleep(sleepMs);

                // Keep the engine clocking so the loopback stream never dries
                // up while the guest is silent.
                PumpRenderSilence();

                if (GetTickCount64() >= nextDefaultCheckMs)
                {
                    nextDefaultCheckMs = GetTickCount64() + 1000;
                    if (DefaultRenderChanged(m_State->enumerator, m_State->device))
                    {
                        NLog::Warning(LOG_TAG, "Default render endpoint changed; re-acquiring");
                        endpointLive = false;
                        break;
                    }
                }

                UINT32 packetLength = 0;
                hr = captureClient->GetNextPacketSize(&packetLength);
                if (FAILED(hr))
                {
                    if (endpointLost(hr))
                    {
                        NLog::Warning(LOG_TAG,
                            "GetNextPacketSize reported endpoint loss: hr=0x%08lx; re-acquiring",
                            static_cast<unsigned long>(hr));
                        endpointLive = false;
                        break;
                    }
                    if (++unknownErrors >= kUnknownErrorLimit)
                    {
                        NLog::Error(LOG_TAG,
                            "GetNextPacketSize failed %u times (last hr=0x%08lx); re-acquiring endpoint",
                            unknownErrors, static_cast<unsigned long>(hr));
                        endpointLive = false;
                    }
                    continue;
                }
                unknownErrors = 0;

                while (packetLength != 0 && !m_StopRequested.load())
                {
                    BYTE*  pData       = nullptr;
                    UINT32 numFrames   = 0;
                    DWORD  flags       = 0;
                    UINT64 devPosition = 0;
                    UINT64 qpcPosition = 0;

                    hr = captureClient->GetBuffer(&pData, &numFrames, &flags,
                                                  &devPosition, &qpcPosition);
                    if (FAILED(hr))
                    {
                        if (endpointLost(hr))
                        {
                            NLog::Warning(LOG_TAG,
                                "GetBuffer reported endpoint loss: hr=0x%08lx; re-acquiring",
                                static_cast<unsigned long>(hr));
                            endpointLive = false;
                        }
                        else
                        {
                            NLog::Error(LOG_TAG, "GetBuffer failed: hr=0x%08lx",
                                        static_cast<unsigned long>(hr));
                            // OUT_OF_ORDER means an earlier packet was never
                            // released; no retry on this client can succeed.
                            if (hr == AUDCLNT_E_OUT_OF_ORDER || ++ioErrors >= kIoErrorLimit)
                            {
                                endpointLive = false;
                            }
                        }
                        break;
                    }

                    const bool silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;

                    // Convert this packet (numFrames device frames) into the
                    // requested output format/channels.
                    const size_t outSamplesThisPacket = static_cast<size_t>(numFrames) * m_Channels;
                    converted.resize(outSamplesThisPacket * m_OutBytesPerSample);

                    // Decoded source frame, reused per frame to keep the mix
                    // matrix a single pass over the interleaved input.
                    srcFrame.resize(deviceCh);

                    for (UINT32 f = 0; f < numFrames; ++f)
                    {
                        for (uint32_t srcCh = 0; srcCh < deviceCh; ++srcCh)
                        {
                            float sampleF = 0.0f;
                            if (!silent && pData != nullptr)
                            {
                                const uint8_t* srcSample =
                                    pData + (static_cast<size_t>(f) * deviceCh + srcCh) * deviceBps;
                                if (deviceFloat && deviceBps == 4)
                                {
                                    std::memcpy(&sampleF, srcSample, sizeof(float));
                                }
                                else if (!deviceFloat && deviceBps == 2)
                                {
                                    int16_t s16 = 0;
                                    std::memcpy(&s16, srcSample, sizeof(int16_t));
                                    sampleF = static_cast<float>(s16) / 32768.0f;
                                }
                                else if (!deviceFloat && deviceBps == 4)
                                {
                                    int32_t s32 = 0;
                                    std::memcpy(&s32, srcSample, sizeof(int32_t));
                                    sampleF = static_cast<float>(s32) / 2147483648.0f;
                                }
                            }
                            srcFrame[srcCh] = sampleF;
                        }

                        for (uint32_t outCh = 0; outCh < m_Channels; ++outCh)
                        {
                            // Mix every source channel into this output channel
                            // using the BS.775 matrix built in Init, so centre
                            // (dialogue) and surround content survive the fold
                            // to stereo instead of being discarded.
                            const float* gains =
                                mixMatrix + static_cast<size_t>(outCh) * deviceCh;
                            float sampleF = 0.0f;
                            for (uint32_t srcCh = 0; srcCh < deviceCh; ++srcCh)
                            {
                                sampleF += srcFrame[srcCh] * gains[srcCh];
                            }

                            // Write in the requested output format.
                            uint8_t* outSample =
                                converted.data() +
                                (static_cast<size_t>(f) * m_Channels + outCh) * m_OutBytesPerSample;

                            if (m_Format == NAudioFormat::FLT)
                            {
                                std::memcpy(outSample, &sampleF, sizeof(float));
                            }
                            else if (m_Format == NAudioFormat::S16)
                            {
                                float clamped = std::max(-1.0f, std::min(1.0f, sampleF));
                                int16_t s16 = static_cast<int16_t>(clamped * 32767.0f);
                                std::memcpy(outSample, &s16, sizeof(int16_t));
                            }
                            else // S32
                            {
                                float clamped = std::max(-1.0f, std::min(1.0f, sampleF));
                                int32_t s32 = static_cast<int32_t>(clamped * 2147483647.0f);
                                std::memcpy(outSample, &s32, sizeof(int32_t));
                            }
                        }
                    }

                    accum.insert(accum.end(), converted.begin(), converted.end());

                    hr = captureClient->ReleaseBuffer(numFrames);
                    if (FAILED(hr))
                    {
                        if (endpointLost(hr))
                        {
                            NLog::Warning(LOG_TAG,
                                "ReleaseBuffer reported endpoint loss: hr=0x%08lx; re-acquiring",
                                static_cast<unsigned long>(hr));
                            endpointLive = false;
                        }
                        else
                        {
                            NLog::Error(LOG_TAG, "ReleaseBuffer failed: hr=0x%08lx; re-acquiring",
                                        static_cast<unsigned long>(hr));
                            // The packet is still outstanding, so every later
                            // GetBuffer would fail with OUT_OF_ORDER.
                            endpointLive = false;
                        }
                        break;
                    }
                    ioErrors = 0;

                    // Emit complete 20ms frames from the accumulator.
                    while (accum.size() >= outFrameBytes)
                    {
                        // Prove whether WASAPI is carrying real samples rather
                        // than repeatedly forwarding AUDCLNT_BUFFERFLAGS_SILENT
                        // silence. Audio RTP packets alone cannot distinguish
                        // those states, so record a throttled RMS/peak meter for
                        // the S16LE format used by the WebRTC Opus pipeline.
                        if (m_Format == NAudioFormat::S16)
                        {
                            const uint64_t frameNumber = deliveredFrames + 1;
                            if (frameNumber <= 3 || (frameNumber % 250) == 0)
                            {
                                const auto* samples =
                                    reinterpret_cast<const int16_t*>(accum.data());
                                const size_t sampleCount = outFrameBytes / sizeof(int16_t);
                                double sumSquares = 0.0;
                                int peak = 0;
                                for (size_t i = 0; i < sampleCount; ++i)
                                {
                                    const int value = static_cast<int>(samples[i]);
                                    peak = std::max(peak, std::abs(value));
                                    const double normalized =
                                        static_cast<double>(value) / 32768.0;
                                    sumSquares += normalized * normalized;
                                }
                                const double rms = sampleCount
                                    ? std::sqrt(sumSquares / static_cast<double>(sampleCount))
                                    : 0.0;
                                NLog::Info(LOG_TAG,
                                    "WASAPI frame #%llu: samples=%zu rms=%.6f peak=%d",
                                    static_cast<unsigned long long>(frameNumber),
                                    sampleCount, rms, peak);
                            }
                        }
                        CaptureCallback primaryCallback;
                        CaptureCallback secondaryCallback;
                        {
                            std::lock_guard<std::mutex> lock(m_CallbackMutex);
                            primaryCallback = m_Callback;
                            secondaryCallback = m_SecondaryCallback;
                        }
                        if (primaryCallback)
                        {
                            primaryCallback(accum.data(), outFrameBytes, nextPts, frameDuration100ns);
                        }
                        if (secondaryCallback)
                        {
                            secondaryCallback(accum.data(), outFrameBytes, nextPts, frameDuration100ns);
                        }
                        nextPts += frameDuration100ns;
                        ++deliveredFrames;
                        accum.erase(accum.begin(), accum.begin() + outFrameBytes);
                    }

                    hr = captureClient->GetNextPacketSize(&packetLength);
                    if (FAILED(hr))
                    {
                        if (endpointLost(hr))
                        {
                            NLog::Warning(LOG_TAG,
                                "GetNextPacketSize reported endpoint loss: hr=0x%08lx; re-acquiring",
                                static_cast<unsigned long>(hr));
                            endpointLive = false;
                        }
                        else
                        {
                            NLog::Error(LOG_TAG, "GetNextPacketSize failed: hr=0x%08lx",
                                        static_cast<unsigned long>(hr));
                        }
                        break;
                    }
                }
            }
        }

        if (mmcssHandle != nullptr)
        {
            AvRevertMmThreadCharacteristics(mmcssHandle);
        }
        if (threadComInit)
        {
            CoUninitialize();
        }

        m_Capturing.store(false);
        NLog::Info(LOG_TAG, "WASAPI loopback capture stopped");
    }

} // namespace nsdk::audio

#endif // _WIN32

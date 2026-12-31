/*
 * NimbusStream SDK — WASAPI Loopback Capture (Windows)
 * AMD ref: AMFAudioCapture component (amf/public/include/components/AudioCapture.h)
 *          On Windows, AMD's AMFAudioCapture uses WASAPI internally.
 * Namespace: nsdk::audio
 *
 * Windows-native system-audio loopback capture using the Windows Audio
 * Session API (WASAPI). This is the Windows equivalent of the Linux
 * PulseAudioCapture / ALSADirectCapture classes and exposes the SAME
 * callback interface for a drop-in replacement in the server pipeline.
 *
 * Capture model (verified against Microsoft Core Audio docs):
 *   1. CoCreateInstance(MMDeviceEnumerator)
 *   2. GetDefaultAudioEndpoint(eRender, eConsole)   ← render endpoint for loopback
 *   3. IMMDevice::Activate(IID_IAudioClient)
 *   4. IAudioClient::Initialize(SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, ...)
 *   5. IAudioClient::GetService(IID_IAudioCaptureClient)
 *   6. Start() → loop: GetNextPacketSize / GetBuffer / ReleaseBuffer
 *
 * Per Microsoft "Loopback Recording": to configure a loopback-mode capture
 * stream, request the default RENDER endpoint (eRender) and pass
 * AUDCLNT_STREAMFLAGS_LOOPBACK to IAudioClient::Initialize. This captures the
 * system mix being played — exactly what cloud gaming needs (the game audio).
 *   https://learn.microsoft.com/en-us/windows/win32/coreaudio/loopback-recording
 *   https://learn.microsoft.com/en-us/windows/win32/coreaudio/capturing-a-stream
 *
 * The device mix format (shared mode) is typically 32-bit float @ 48kHz
 * stereo. We convert to the requested NAudioFormat (FLT or S16) and deliver
 * fixed 20ms frames to match the Opus encoder frame size.
 *
 * Requires: ole32.lib (COM), avrt.lib (MMCSS thread priority).
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32

#include "transports/transport-common/Audio.h"

#include <atomic>
#include <thread>
#include <functional>
#include <cstdint>
#include <string>
#include <vector>
#include <memory>
#include <mutex>

namespace nsdk::audio
{
    // =========================================================================
    // WASAPILoopbackCapture — system audio loopback capture via WASAPI
    //
    // Drop-in replacement for PulseAudioCapture / ALSADirectCapture: same
    // CaptureCallback signature so the server pipeline is platform-agnostic.
    //
    // Thread safety: Init/Terminate are NOT reentrant. The callbacks are
    // invoked from the dedicated capture thread.
    // =========================================================================

    class WASAPILoopbackCapture
    {
    public:
        typedef std::unique_ptr<WASAPILoopbackCapture> Ptr;

        // Same callback signature as PulseAudioCapture/ALSADirectCapture:
        //   (pcmData, dataSize, pts, duration)  — pts/duration in 100ns units
        using CaptureCallback = std::function<void(const uint8_t*, size_t, int64_t, int64_t)>;

    public:
        WASAPILoopbackCapture();
        ~WASAPILoopbackCapture();

        // Non-copyable, non-movable (owns COM resources + capture thread)
        WASAPILoopbackCapture(const WASAPILoopbackCapture&) = delete;
        WASAPILoopbackCapture& operator=(const WASAPILoopbackCapture&) = delete;

        /// Initialize WASAPI loopback capture from the default render endpoint.
        /// @param sampleRate   Desired output sample rate in Hz (48000 for Opus).
        /// @param channels     Desired output channel count (2 = stereo)
        /// @param format       Desired output format (FLT for Opus, S16 for PCM)
        /// @param callback     Called on the capture thread with PCM frames
        /// @param secondaryCallback Optional direct raw-PCM consumer. It is
        ///                          published before the capture thread starts,
        ///                          avoiding a race that can silently lose the
        ///                          WebRTC audio feed.
        /// @return false only for invalid arguments or a COM failure. A missing
        ///         render endpoint is not a failure: the capture thread keeps
        ///         retrying and starts delivering once one appears.
        bool Init(uint32_t sampleRate, uint32_t channels, NAudioFormat format,
                  CaptureCallback callback,
                  CaptureCallback secondaryCallback = {});

        /// Stop capture thread and release WASAPI/COM resources.
        void Terminate();

        /// Set a secondary callback for a raw PCM feed (e.g. WebRTC audio track).
        /// Invoked on the capture thread alongside the primary callback.
        void SetSecondaryCallback(CaptureCallback callback);

        bool IsCapturing() const noexcept { return m_Capturing.load(); }
        uint32_t GetSampleRate() const noexcept { return m_SampleRate; }
        uint32_t GetChannels() const noexcept { return m_Channels; }
        NAudioFormat GetFormat() const noexcept { return m_Format; }

    private:
        void CaptureThread();

        /// Acquire the current default render endpoint and start a loopback
        /// capture stream on it: GetDefaultAudioEndpoint -> Activate ->
        /// GetMixFormat -> Initialize(SHARED|LOOPBACK) -> GetService -> Start.
        /// Safe to call again after ReleaseEndpoint(), which is how the capture
        /// thread recovers from AUDCLNT_E_DEVICE_INVALIDATED.
        bool AcquireEndpoint();

        /// Stop and release the per-endpoint interfaces (capture client, audio
        /// client, mix format, device), leaving the enumerator and COM
        /// initialization intact so the endpoint can be re-acquired.
        void ReleaseEndpoint();

        /// Start a shared-mode render stream of pure silence on the same
        /// endpoint the loopback capture is attached to.
        ///
        /// WASAPI loopback has nothing to hand us while no application is
        /// rendering: "WASAPI copies the output stream from the audio engine
        /// into the loopback application's capture buffer", and an idle endpoint
        /// produces no output stream at all, so GetNextPacketSize stays at 0
        /// indefinitely. Measured on the streaming VM: zero captured frames over
        /// six minutes while the game was silent, which left the browser's Opus
        /// track with no RTP and a jitter buffer full of concealment.
        ///
        /// Keeping one silent render stream open makes the engine clock
        /// continuously, so loopback delivers an unbroken 48 kHz stereo stream:
        /// silence when nothing plays, real audio the moment something does.
        /// Pairing a render stream with a loopback capture stream is the pattern
        /// Microsoft documents for loopback recording.
        ///   https://learn.microsoft.com/en-us/windows/win32/coreaudio/loopback-recording
        ///   https://learn.microsoft.com/en-us/windows/win32/coreaudio/rendering-a-stream
        ///
        /// Non-fatal: capture still works whenever something else is rendering.
        bool StartSilenceRender();

        /// Top the silence render buffer back up. Called from the capture poll
        /// loop, so it needs no thread of its own.
        void PumpRenderSilence();

        /// Create the device enumerator if it is not already held. Recreated on
        /// recovery because a Windows-audio-service restart invalidates it too.
        bool EnsureEnumerator();

        /// Build the device-layout -> output-layout mixing matrix.
        ///
        /// The endpoint mix format can be any channel count and layout (5.1 and
        /// 7.1 are common once a game or the user selects a surround endpoint).
        /// Picking source channel N for output channel N would silently discard
        /// centre (dialogue) and surround content, so the matrix applies the
        /// ITU-R BS.775-3 stereo downmix coefficients keyed off the
        /// WAVEFORMATEXTENSIBLE channel mask instead.
        ///
        /// @param deviceChannels Endpoint channel count from the mix format.
        /// @param channelMask    dwChannelMask from WAVEFORMATEXTENSIBLE, or 0
        ///                       when the endpoint reports a non-extensible
        ///                       format (a standard layout is then inferred).
        void BuildDownmixMatrix(uint32_t deviceChannels, uint32_t channelMask);

        // Opaque WASAPI/COM state (keeps Windows headers out of this header).
        struct WASAPIState;
        std::unique_ptr<WASAPIState>    m_State;

        std::thread             m_Thread;
        std::atomic<bool>       m_StopRequested{false};
        std::atomic<bool>       m_Capturing{false};

        // Callback publication and invocation are synchronized. Capture copies
        // both callbacks under this mutex, then invokes the copies without
        // holding it so a transport callback can never block configuration.
        std::mutex              m_CallbackMutex;
        CaptureCallback         m_Callback;
        CaptureCallback         m_SecondaryCallback;

        // Requested output parameters
        uint32_t                m_SampleRate    = 48000;
        uint32_t                m_Channels      = 2;
        NAudioFormat            m_Format        = NAudioFormat::FLT;

        // 20ms output frame (matches Opus); bytes per output sample
        uint32_t                m_OutBytesPerSample = 4;    // FLT=4, S16=2

        // Row-major mixing gains, m_Channels rows x deviceChannels columns:
        // index [outCh * deviceChannels + srcCh]. Built once in Init and only
        // read by the capture thread.
        std::vector<float>      m_DownmixMatrix;
    };

} // namespace nsdk::audio

#endif // _WIN32

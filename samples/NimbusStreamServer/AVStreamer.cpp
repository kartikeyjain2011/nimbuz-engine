// SPDX-License-Identifier: GPL-3.0-only
// Parts of this file come from Sunshine (https://github.com/LizardByte/Sunshine),
// Copyright (c) LizardByte and the Sunshine contributors, GPL-3.0-only.
// Changed for the Nimbuz streaming engine by NimbusPlay, 2025-2026.
// This notice goes before any other licence note in this file.

// MIT License — Copyright (c) 2025 NimbusPlay
//
// AVStreamer — A/V capture pump + callback handler (Implementation)
//
// AMD ref: samples/RemoteDesktopServer/AVStreamer.cpp
// Follows AMD's AVStreamer 1:1 with NvFBC/CUDA/NVENC instead of AMF.

#include "AVStreamer.h"

#include <algorithm>
#include <iostream>
#include <chrono>
#include <cstring>
#include <cstdlib>

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
#else
    #include <pthread.h>
    #include <sched.h>
    #include <sys/resource.h>
    #include <cerrno>
#endif

namespace
{
    // Lowest rate a player may switch to; anything below is clamped up.
    constexpr uint32_t kMinSwitchFps = 24;

    // ── Capture/encode thread priority elevation (frame-stability fix) ───────
    // The capture thread runs the whole capture→encode→lock→send loop inline and
    // must hit a 1/fps deadline (16.6 ms @60). Inside a few-vCPU gaming VM the
    // GAME saturates the CPU, so at default priority the OS preempts this thread
    // and frames land late → visible jitter/lag. Sunshine (our stability
    // reference) runs its capture/encode at elevated priority for this reason.
    //
    // Flag-gated, default OFF (NIMBUS_CAPTURE_THREAD_PRIORITY=1) so existing
    // behavior is byte-for-byte preserved unless explicitly opted in. The encode
    // work per frame is short, so HIGHEST (not real-time/TIME_CRITICAL) is enough
    // to win the scheduler each frame without starving the game's audio/input
    // threads. On Linux we nudge the nice level down (SCHED_OTHER) rather than
    // taking a real-time class, which would require CAP_SYS_NICE and risks
    // starving the guest.
    inline void ApplyCaptureThreadPriorityIfEnabled()
    {
        const char* e = std::getenv("NIMBUS_CAPTURE_THREAD_PRIORITY");
        if (!e || e[0] != '1')
        {
            return; // default OFF — unchanged behavior
        }
#ifdef _WIN32
        // THREAD_PRIORITY_HIGHEST: above all normal-priority game threads, but
        // still below TIME_CRITICAL so we never monopolize a core.
        if (SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST))
        {
            std::cerr << "[AVStreamer] capture thread priority raised (HIGHEST) "
                         "— NIMBUS_CAPTURE_THREAD_PRIORITY=1\n";
        }
        else
        {
            std::cerr << "[AVStreamer] SetThreadPriority(HIGHEST) FAILED err="
                      << GetLastError() << "\n";
        }
#else
        // Lower the nice value of this thread (SCHED_OTHER). -10 gives the loop a
        // strong scheduling edge over the game without a real-time class.
        errno = 0;
        if (setpriority(PRIO_PROCESS, 0, -10) == 0)
        {
            std::cerr << "[AVStreamer] capture thread nice set to -10 "
                         "— NIMBUS_CAPTURE_THREAD_PRIORITY=1\n";
        }
        else
        {
            std::cerr << "[AVStreamer] setpriority(-10) failed (needs CAP_SYS_NICE) errno="
                      << errno << "\n";
        }
#endif
    }
} // anonymous namespace

namespace nsdk
{

using namespace transport_common;


AVStreamer::AVStreamer()
{
}

AVStreamer::~AVStreamer()
{
    Terminate();
}

bool AVStreamer::Init(video::NvFBCCapture* videoCapture,
                      video::MonoscopicVideoOutput* videoOutput,
                      video::VideoTransmitterAdapter::Ptr videoTransmitterAdapter,
                      audio::AudioOutput::Ptr audioOutput,
                      audio::TransmitterAdapter::Ptr audioTransmitterAdapter,
                      util::QoS::Ptr qos,
                      CUcontext cudaCtx)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);

    m_VideoCapture = videoCapture;
    m_VideoOutput = videoOutput;
    m_VideoTransmitterAdapter = videoTransmitterAdapter;

    m_AudioOutput = audioOutput;
    m_AudioTransmitterAdapter = audioTransmitterAdapter;
    {
        std::lock_guard<std::mutex> sessionsLock(m_VideoSessionsMutex);
        m_QoS = qos;
    }
    m_CudaCtx = cudaCtx;

    // ── Phase 1 zero-copy input ──────────────────────────────────────────────
    // When on, CaptureVideo() submits the capture's own stable CUDA buffer
    // directly instead of copying it into m_OwnedCudaBuffer first. On Windows
    // the DXGI capture's linear buffer persists across grabs and the encoder
    // consumes it before SubmitCapturedFrame returns (copy into its async ring,
    // or direct registration in synchronous zero-copy mode), so the extra
    // full-frame copy is pure overhead there.
#ifdef _WIN32
    m_ZeroCopyInput = true;
#endif
    if (const char* e = std::getenv("NIMBUS_ZEROCOPY_INPUT"))
    {
        m_ZeroCopyInput = (e[0] == '1');
    }
    if (m_ZeroCopyInput)
    {
        std::cerr << "[AVStreamer] Capture buffer goes straight to the encoder "
                     "(no intermediate m_OwnedCudaBuffer copy)\n";
    }

    // ── Sunshine 1:1: start capture+encode immediately on Init (video.cpp:2536)
    // Sunshine's capture() starts the encode_run loop BEFORE any client connects.
    // The encode loop runs forever (while(true) in encode_run, line 2082). Frames
    // are encoded continuously; the videoBroadcastThread sends them to connected
    // sessions. If no sessions are connected, frames are simply not transmitted
    // (the transport's SendVideoFrame broadcast skips empty session maps).
    //
    // This ensures:
    // a) The encoder is warm and producing IDRs before any client arrives
    // b) Client connect → ForceKeyFrame → next frame is IDR → browser decodes immediately
    // c) Client disconnect does NOT stop capture → reconnect gets video instantly
    // d) No NvFBC InitOnCaptureThread/DestroySession churn on reconnect
    if (m_VideoCapture && m_CudaCtx && !m_VideoCaptureRunning.load())
    {
        m_VideoCaptureStopRequested.store(false);
        m_VideoCaptureRunning.store(true);
        m_VideoCaptureThread = std::thread(&AVStreamer::VideoCaptureThreadFunc, this);
        std::cerr << "[AVStreamer] Video capture started (Sunshine persistent-encode pattern)\n";
    }

    return true;
}

void AVStreamer::Terminate()
{
    // Stop capture thread (only on server shutdown — Sunshine pattern)
    m_VideoCaptureStopRequested.store(true);
    if (m_VideoCaptureThread.joinable())
    {
        m_VideoCaptureThread.join();
    }

    // A queued switch's reply targets the transport, which is shut down after
    // the streamer; drop it rather than answer into a dying session.
    {
        std::lock_guard<std::mutex> lock(m_FpsSwitchMutex);
        m_PendingFpsSwitch.reset();
        m_FpsSwitchEnabled = false;
        m_SetDisplayRefresh = nullptr;
    }

    // Clean up NvFBC session (the thread no longer does this on exit)
    if (m_VideoCapture && m_CudaCtx)
    {
        cuCtxPushCurrent(m_CudaCtx);
        m_VideoCapture->DestroySessionKeepHandle();
        m_VideoCapture->ReleaseContext();
        CUcontext dummy;
        cuCtxPopCurrent(&dummy);
    }

    std::lock_guard<std::recursive_mutex> lock(m_Guard);

    m_AudioTransmitterAdapter.reset();
    m_AudioOutput.reset();

    m_VideoTransmitterAdapter.reset();
    m_VideoOutput = nullptr;
    m_VideoCapture = nullptr;
    util::QoS::Ptr qos;   // released after the leaf lock
    {
        std::lock_guard<std::mutex> sessionsLock(m_VideoSessionsMutex);
        qos.swap(m_QoS);
    }

    // Free owned CUDA buffer
    if (m_OwnedCudaBuffer != 0 && m_CudaCtx != nullptr)
    {
        cuCtxPushCurrent(m_CudaCtx);
        cuMemFree(m_OwnedCudaBuffer);
        CUcontext dummy;
        cuCtxPopCurrent(&dummy);
        m_OwnedCudaBuffer = 0;
        m_OwnedCudaBufferSize = 0;
    }

    m_CudaCtx = nullptr;
}

void AVStreamer::OnSessionDisconnected(SessionHandle session)
{
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        {
            std::lock_guard<std::mutex> sessionsLock(m_VideoSessionsMutex);
            m_SessionsVideo.erase(session);
            m_VideoViewers.store(m_SessionsVideo.size());
        }
        if (m_VideoTransmitterAdapter)
        {
            m_VideoTransmitterAdapter->UnregisterSession(session);
        }
        if (m_QoS)
        {
            m_QoS->UnregisterSession(session);
        }
        m_SessionsAudio.erase(session);
        if (m_AudioTransmitterAdapter)
        {
            m_AudioTransmitterAdapter->UnregisterSession(session);
        }
    }
    // ── Sunshine 1:1: DO NOT stop capture on disconnect (video.cpp:2082)
    // Sunshine's encode_run is while(true) — it never stops when clients leave.
    // The capture thread keeps running so the next client gets immediate video.
    // Only Terminate() (server shutdown) stops the capture thread.
    StopAudioCaptureIfNecessary();
    std::cerr << "[AVStreamer] Session " << session << " disconnected (capture continues)\n";
}

void AVStreamer::StopVideoCaptureIfNecessary()
{
    bool stop = false;
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        stop = m_SessionsVideo.empty();
    }

    if (stop && m_VideoCaptureRunning.load())
    {
        m_VideoCaptureStopRequested.store(true);
        if (m_VideoCaptureThread.joinable())
        {
            m_VideoCaptureThread.join();
        }
        std::cerr << "[AVStreamer] Video capture stopped\n";
    }
}

void AVStreamer::StopAudioCaptureIfNecessary()
{
    // Audio capture thread — future implementation
}

// ── VideoSenderCallback (AMD 1:1) ───────────────────────────────────────────

void AVStreamer::OnVideoStreamSubscribed(SessionHandle session, StreamID streamID)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    if (streamID != DEFAULT_STREAM)
    {
        std::cerr << "[AVStreamer] Session " << session << " tried to subscribe to invalid stream " << streamID << "\n";
        return;
    }
    if (!m_VideoTransmitterAdapter)
    {
        std::cerr << "[AVStreamer] Not initialized\n";
        return;
    }

    {
        std::lock_guard<std::mutex> sessionsLock(m_VideoSessionsMutex);
        m_SessionsVideo.emplace(session);
        m_VideoViewers.store(m_SessionsVideo.size());
    }
    bool newlyRegistered = m_VideoTransmitterAdapter->RegisterSession(session);
    if (newlyRegistered)
    {
        // ── Sunshine 1:1: capture thread is already running (started in Init).
        // No thread start needed here. The encoder is already warm and producing
        // frames. We just register the session so SendVideoFrame broadcasts to it.

        // NVIDIA deferred init: the encoder may not be ready yet (it inits
        // on the capture thread's first frame). SendInitToSession will send
        // the cached init block if available, or the init block will be sent
        // once the encoder initializes and calls SendVideoInit().
        if (m_VideoOutput && m_VideoOutput->IsInitialized())
        {
            m_VideoTransmitterAdapter->SendInitToSession(session);
        }
        else
        {
            // Init block will be sent by MonoscopicVideoOutput::InitEncoderOnCaptureThread()
            // via SendVideoInit() which caches it for all registered sessions.
            std::cerr << "[AVStreamer] Session " << session << " registered, init block pending (NVENC deferred)\n";
        }
        std::cerr << "[AVStreamer] Session " << session << " registered for video stream " << streamID << "\n";
    }
    else
    {
        std::cerr << "[AVStreamer] Session " << session << " already registered for video stream " << streamID << "\n";
    }
}

void AVStreamer::OnVideoStreamUnsubscribed(SessionHandle session, StreamID streamID)
{
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (streamID != DEFAULT_STREAM || !m_VideoTransmitterAdapter) return;

        m_VideoTransmitterAdapter->UnregisterSession(session);
        {
            std::lock_guard<std::mutex> sessionsLock(m_VideoSessionsMutex);
            m_SessionsVideo.erase(session);
            m_VideoViewers.store(m_SessionsVideo.size());
        }
        if (m_QoS) m_QoS->UnregisterSession(session);
        std::cerr << "[AVStreamer] Session " << session << " unsubscribed from video stream " << streamID << "\n";
    }
    // ── Sunshine 1:1: DO NOT stop capture here. Capture is persistent.
}

void AVStreamer::OnReadyToReceiveVideo(SessionHandle session, StreamID streamID, InitID initID)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    if (streamID != DEFAULT_STREAM || !m_VideoTransmitterAdapter) return;

    m_VideoTransmitterAdapter->UpdateSession(session, initID);

    // AMD 1:1: AVStreamer::OnReadyToReceiveVideo() calls m_VideoOutput->ForceKeyFrame()
    // after UpdateSession(). Forces IDR so the new client can decode immediately.
    if (m_VideoOutput)
    {
        m_VideoOutput->ForceKeyFrame();
    }
    std::cerr << "[AVStreamer] Session " << session << " ready for video, initID=" << initID << " — IDR forced\n";
}

void AVStreamer::OnForceUpdateRequest(StreamID streamID)
{
    // AMD 1:1: OnForceUpdateRequest() calls m_VideoOutput->ForceKeyFrame().
    // Server-initiated or client-requested IDR.
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    if (streamID != DEFAULT_STREAM || !m_VideoOutput) return;

    m_VideoOutput->ForceKeyFrame();
    std::cerr << "[AVStreamer] IDR forced for stream " << streamID << "\n";
}

void AVStreamer::OnVideoRequestInit(SessionHandle session, StreamID streamID)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    if (streamID != DEFAULT_STREAM || !m_VideoTransmitterAdapter) return;

    m_VideoTransmitterAdapter->SendInitToSession(session);
}

void AVStreamer::OnBitrateChangeReceiverRequest(SessionHandle session, StreamID streamID, int64_t bitrate)
{
    {
        // Held across the call: Terminate() clears m_VideoOutput under this lock
        // before its owner frees it. SetBitrate only stores into a mailbox.
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (streamID != DEFAULT_STREAM || !m_VideoOutput) return;
        m_VideoOutput->SetBitrate(static_cast<uint32_t>(bitrate));
    }
    std::cerr << "[AVStreamer] Bitrate changed to " << (bitrate / 1000000) << " Mbps by client " << session << "\n";
}

void AVStreamer::OnFramerateChangeReceiverRequest(SessionHandle session, StreamID streamID, float framerate)
{
    float applied = 0.0f;
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (streamID != DEFAULT_STREAM || !m_VideoOutput) return;

        // AMD sets AMF_DISPLAYCAPTURE_FRAMERATE here; DXGI/NvFBC capture has no rate
        // property, so the reduction is a submit gate in CaptureVideo().
        applied = ApplyReducedFramerate(framerate);
    }
    std::cerr << "[AVStreamer] Framerate " << framerate << " requested by client " << session
              << " -> " << applied << " fps\n";
}

float AVStreamer::ApplyReducedFramerate(float framerate)
{
    uint32_t playerFps = 0;
    {
        std::lock_guard<std::mutex> lock(m_FpsSwitchMutex);
        if (m_FpsSwitchEnabled) playerFps = m_FpsActive;
    }

    // The player's pick is the session frame rate; QoS and receiver requests
    // may only lower it. A request at or above it removes the gate.
    const bool reduce = framerate > 0.0f && (playerFps == 0 || framerate < static_cast<float>(playerFps));
    m_TargetCaptureFps.store(reduce ? framerate : 0.0f);

    // NVENC belongs to the capture thread; the mailbox applies it there.
    const uint32_t encoderFps = reduce ? static_cast<uint32_t>(framerate + 0.5f) : playerFps;
    if (encoderFps != 0 && m_VideoOutput) m_VideoOutput->RequestFramerate(encoderFps);
    return reduce ? framerate : static_cast<float>(playerFps);
}

void AVStreamer::OnResolutionChangeReceiverRequest(SessionHandle session, StreamID streamID, const NSize& resolution)
{
    video::MonoscopicVideoOutput* videoOutput = nullptr;
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        videoOutput = m_VideoOutput;
    }
    if (streamID != DEFAULT_STREAM || !videoOutput) return;

    // Not applied: the NVENC input ring is registered at the init size and capture
    // is not rescaled, so a reconfigure here either fails the copy (larger) or
    // encodes a crop (smaller), and it would run off the capture thread.
    std::cerr << "[AVStreamer] Resolution " << resolution.width << "x" << resolution.height
              << " requested by client " << session << " ignored (runtime resize unsupported)\n";
}

// ── Live frame-rate switch ──────────────────────────────────────────────────
//
// GeForce NOW model: the player's frame rate is a session setting, not an ABR
// output. The VM display refreshes at (at least) that rate so the game and DWM
// render it, capture paces to it, and NVENC is configured for it so CBR/VBV
// budgets bits per frame correctly. Bandwidth adaptation stays bitrate-only.

void AVStreamer::EnableFramerateSwitching(uint32_t currentFps, uint32_t maxFps, uint32_t displayHz,
                                          DisplayRefreshSetter setDisplayRefresh)
{
    std::lock_guard<std::mutex> lock(m_FpsSwitchMutex);
    m_FpsActive = currentFps;
    m_FpsWanted = currentFps;
    m_FpsServerCeiling = (std::max)((std::max)(maxFps, currentFps), kMinSwitchFps);
    m_FpsCeiling = m_FpsServerCeiling;
    m_DisplayHz = displayHz;
    m_SetDisplayRefresh = std::move(setDisplayRefresh);
    m_FpsSwitchEnabled = currentFps > 0;
}

FramerateSwitchState AVStreamer::FramerateStateLocked() const
{
    FramerateSwitchState state;
    state.result = FramerateSwitchResult::UNCHANGED;
    state.requested = static_cast<uint16_t>(m_FpsActive);
    state.active = static_cast<uint16_t>(m_FpsActive);
    state.ceiling = static_cast<uint16_t>(m_FpsCeiling);
    state.displayHz = static_cast<uint16_t>(m_DisplayHz);
    return state;
}

bool AVStreamer::GetFramerateSwitchState(StreamID streamID, FramerateSwitchState& state) const
{
    if (streamID != DEFAULT_STREAM) return false;
    std::lock_guard<std::mutex> lock(m_FpsSwitchMutex);
    if (!m_FpsSwitchEnabled) return false;
    state = FramerateStateLocked();
    return true;
}

bool AVStreamer::OnFramerateSwitchRequest(SessionHandle session, StreamID streamID, uint32_t fps,
                                          uint32_t sequence, FramerateSwitchReply reply)
{
    if (streamID != DEFAULT_STREAM || !reply) return false;

    FramerateSwitchState immediate;
    {
        std::lock_guard<std::mutex> lock(m_FpsSwitchMutex);
        if (!m_FpsSwitchEnabled || !m_VideoCaptureRunning.load()) return false;

        immediate = FramerateStateLocked();
        immediate.sequence = sequence;

        const uint32_t target = std::clamp(fps, kMinSwitchFps, m_FpsCeiling);
        const bool clamped = (target != fps);
        if (m_PendingFpsSwitch || m_FpsSwitchApplying)
        {
            immediate.result = FramerateSwitchResult::REJECTED_BUSY;
        }
        else if (target == m_FpsActive && target == m_FpsWanted)
        {
            immediate.result = clamped ? FramerateSwitchResult::CLAMPED
                                       : FramerateSwitchResult::UNCHANGED;
        }
        else
        {
            m_PendingFpsSwitch = PendingFramerateSwitch{target, sequence, clamped, std::move(reply)};
            std::cerr << "[AVStreamer] Frame-rate switch to " << target << " fps queued by client "
                      << session << " (requested " << fps << ", seq " << sequence << ")\n";
            return true;
        }
    }

    reply(immediate);
    return true;
}

void AVStreamer::ApplyPendingFramerateSwitch()
{
    PendingFramerateSwitch pending;
    DisplayRefreshSetter setDisplayRefresh;
    {
        std::lock_guard<std::mutex> lock(m_FpsSwitchMutex);
        if (!m_PendingFpsSwitch) return;
        pending = std::move(*m_PendingFpsSwitch);
        m_PendingFpsSwitch.reset();
        m_FpsSwitchApplying = true;
        setDisplayRefresh = m_SetDisplayRefresh;
    }

    // Display first: a desktop that refreshes slower than capture paces only
    // yields duplicated frames at the higher rate.
    const uint32_t displayHz = setDisplayRefresh ? setDisplayRefresh(pending.fps) : 0;

    {
        std::lock_guard<std::mutex> lock(m_FpsSwitchMutex);
        m_FpsWanted = pending.fps;
    }
    ApplyFramerateForDisplay(displayHz);

    FramerateSwitchState state;
    {
        std::lock_guard<std::mutex> lock(m_FpsSwitchMutex);
        m_FpsSwitchApplying = false;
        state = FramerateStateLocked();
    }
    state.result = (pending.clamped || state.active < pending.fps) ? FramerateSwitchResult::CLAMPED
                                                                   : FramerateSwitchResult::APPLIED;
    state.sequence = pending.sequence;

    std::cerr << "[AVStreamer] Frame-rate switch applied: " << state.active << " fps for " << pending.fps
              << " (display " << state.displayHz << " Hz, seq " << pending.sequence << ")\n";
    if (pending.reply) pending.reply(state);
}

void AVStreamer::ApplyFramerateForDisplay(uint32_t displayHz)
{
    uint32_t fps = 0;
    {
        std::lock_guard<std::mutex> lock(m_FpsSwitchMutex);
        if (!m_FpsSwitchEnabled) return;
        if (displayHz != 0) m_DisplayHz = displayHz;
        // Above the display's refresh there are only repeated frames to send.
        // Windows reports 59.94 as 59, hence the one hertz of slack.
        fps = (displayHz != 0 && displayHz + 1 < m_FpsWanted) ? displayHz : m_FpsWanted;
        // Publish the rate before touching the encoder: a QoS reset that lands in
        // between reads m_FpsActive in ApplyReducedFramerate and would otherwise
        // re-request the old rate into the encoder mailbox.
        m_FpsActive = fps;
    }
    // Otherwise QoS keeps restoring its startup ceiling over the player's pick.
    if (m_QoS) m_QoS->SetMaxFramerate(static_cast<float>(fps));

    // GrabFrame is the single pacer; the frame-skip gate would only fight it.
    if (m_VideoCapture) m_VideoCapture->SetTargetFPS(fps);
    m_TargetCaptureFps.store(0.0f);
    if (m_VideoOutput) m_VideoOutput->RequestFramerate(fps);
}

// ── Live resolution switch ──────────────────────────────────────────────────
//
// Same model as the frame rate: the player's pick is queued on the DataChannel
// thread and applied on the capture thread, which owns the display mode, the
// DXGI duplication and the NVENC session. Sizes are pixels; clients that only
// know the four ladder codes are translated at the edges.

void AVStreamer::EnableResolutionSwitching(uint32_t activeWidth, uint32_t activeHeight,
                                           const video::ModeLimits& limits,
                                           const std::vector<video::DisplayMode>& modes,
                                           DisplayModeSetter setDisplayMode)
{
    std::lock_guard<std::mutex> lock(m_ResSwitchMutex);
    if (activeWidth == 0 || activeHeight == 0) return;
    m_ResWidth = activeWidth;
    m_ResHeight = activeHeight;
    m_ResServerLimits = m_ResLimits = limits;
    m_ResServerModes = m_ResModes = video::UsableModes(modes, limits);
    m_SetDisplayMode = std::move(setDisplayMode);
    m_ResSwitchEnabled = !m_ResModes.empty();
}

transport_common::VideoModeState AVStreamer::VideoModeStateLocked() const
{
    transport_common::VideoModeState state;
    state.requestedWidth  = static_cast<uint16_t>(m_PendingResSwitch ? m_PendingResSwitch->width : m_ResWidth);
    state.requestedHeight = static_cast<uint16_t>(m_PendingResSwitch ? m_PendingResSwitch->height : m_ResHeight);
    state.activeWidth     = static_cast<uint16_t>(m_ResWidth);
    state.activeHeight    = static_cast<uint16_t>(m_ResHeight);
    return state;
}

bool AVStreamer::GetVideoModeState(StreamID streamID, transport_common::VideoModeState& state) const
{
    if (streamID != DEFAULT_STREAM) return false;
    std::lock_guard<std::mutex> lock(m_ResSwitchMutex);
    if (!m_ResSwitchEnabled) return false;
    state = VideoModeStateLocked();
    return true;
}

std::vector<transport_common::VideoModeInfo> AVStreamer::GetVideoModes(StreamID streamID) const
{
    std::vector<transport_common::VideoModeInfo> list;
    if (streamID != DEFAULT_STREAM) return list;
    std::lock_guard<std::mutex> lock(m_ResSwitchMutex);
    if (!m_ResSwitchEnabled) return list;
    for (const video::DisplayMode& mode : m_ResModes)
    {
        transport_common::VideoModeInfo info{static_cast<uint16_t>(mode.width), static_cast<uint16_t>(mode.height)};
        for (const uint32_t fps : video::EvenFrameRates(mode.rates)) info.fps.push_back(static_cast<uint16_t>(fps));
        list.push_back(std::move(info));
    }
    return list;
}

// The older exchange reports rungs; its clients drop a state above the ceiling.
transport_common::ResolutionSwitchState AVStreamer::ToLadderState(const transport_common::VideoModeState& mode) const
{
    transport_common::ResolutionSwitchState state;
    state.result = mode.result;
    state.sequence = mode.sequence;
    state.ceiling = video::LadderCodeFor(m_ResLimits.ceilingHeight);
    state.active = (std::min)(video::LadderCodeFor(mode.activeHeight), state.ceiling);
    state.requested = (std::min)(video::LadderCodeFor(mode.requestedHeight), state.ceiling);
    return state;
}

bool AVStreamer::GetResolutionSwitchState(StreamID streamID, transport_common::ResolutionSwitchState& state) const
{
    transport_common::VideoModeState mode;
    if (!GetVideoModeState(streamID, mode)) return false;
    state = ToLadderState(mode);
    return true;
}

bool AVStreamer::OnResolutionSwitchRequest(SessionHandle session, StreamID streamID, uint8_t code,
                                           uint32_t sequence, transport_common::ResolutionSwitchReply reply)
{
    if (!reply || code >= video::kResolutionLadderSize) return false;
    const video::LadderRung& rung = video::kResolutionLadder[code];
    return OnVideoModeRequest(session, streamID, rung.width, rung.height, sequence,
        [this, reply = std::move(reply)](const transport_common::VideoModeState& state) {
            reply(ToLadderState(state));
        });
}

bool AVStreamer::OnVideoModeRequest(SessionHandle session, StreamID streamID, uint32_t width, uint32_t height,
                                    uint32_t sequence, transport_common::VideoModeReply reply)
{
    if (streamID != DEFAULT_STREAM || !reply) return false;

    transport_common::VideoModeState immediate;
    {
        std::lock_guard<std::mutex> lock(m_ResSwitchMutex);
        if (!m_ResSwitchEnabled || !m_VideoCaptureRunning.load()) return false;

        immediate = VideoModeStateLocked();
        immediate.sequence = sequence;

        const auto target = video::PickDisplayMode(m_ResModes, width, height, m_ResLimits);
        const bool clamped = target && (target->width != width || target->height != height);
        if (!target)
        {
            immediate.result = transport_common::ResolutionSwitchResult::REJECTED_PROTOCOL;
        }
        else if (m_PendingResSwitch || m_ResSwitchApplying)
        {
            immediate.result = transport_common::ResolutionSwitchResult::REJECTED_BUSY;
        }
        else if (target->width == m_ResWidth && target->height == m_ResHeight)
        {
            immediate.result = clamped ? transport_common::ResolutionSwitchResult::CLAMPED
                                       : transport_common::ResolutionSwitchResult::UNCHANGED;
        }
        else
        {
            m_PendingResSwitch =
                PendingResolutionSwitch{target->width, target->height, sequence, clamped, std::move(reply)};
            std::cerr << "[AVStreamer] Resolution switch to " << target->width << "x" << target->height
                      << " queued by client " << session << " (asked " << width << "x" << height
                      << ", seq " << sequence << ")\n";
            return true;
        }
    }

    reply(immediate);
    return true;
}

// A modeset invalidates the duplication; DuplicateOutput1 can fail for a moment
// while the desktop settles, so retry like the ACCESS_LOST path.
bool AVStreamer::RecreateCapture()
{
    for (int attempt = 0; attempt < 10; ++attempt)
    {
        if (m_VideoCapture->RecreateSession()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    return false;
}

// ── Start of a session ──────────────────────────────────────────────────────
//
// Queued like a player's own pick, so the capture thread applies it as soon as
// it runs. It replaces whatever the previous player left waiting.

void AVStreamer::OnSessionStart(StreamID streamID, const SessionPicture& limit, const SessionPicture& start)
{
    if (streamID != DEFAULT_STREAM) return;

    uint32_t width = 0, height = 0;
    video::ModeLimits plan;
    {
        std::lock_guard<std::mutex> lock(m_ResSwitchMutex);
        if (!m_ResSwitchEnabled) return;
        const auto pixels = [](uint32_t w, uint32_t h) { return static_cast<uint64_t>(w) * h; };
        m_ResLimits = m_ResServerLimits;
        if (pixels(limit.width, limit.height) != 0 &&
            pixels(limit.width, limit.height) < pixels(m_ResLimits.ceilingWidth, m_ResLimits.ceilingHeight))
        {
            m_ResLimits.ceilingWidth = limit.width;
            m_ResLimits.ceilingHeight = limit.height;
        }
        m_ResModes = video::UsableModes(m_ResServerModes, m_ResLimits);
        plan = m_ResLimits;

        width = start.width ? start.width : m_ResWidth;
        height = start.height ? start.height : m_ResHeight;
        const auto target = video::PickDisplayMode(m_ResModes, width, height, m_ResLimits);
        m_PendingResSwitch.reset();
        if (target)
        {
            width = target->width;
            height = target->height;
            if (width != m_ResWidth || height != m_ResHeight)
                m_PendingResSwitch = PendingResolutionSwitch{width, height, 0, false, {}};
        }
    }

    std::lock_guard<std::mutex> lock(m_FpsSwitchMutex);
    if (!m_FpsSwitchEnabled) return;
    m_FpsCeiling = limit.fps ? std::clamp(limit.fps, kMinSwitchFps, m_FpsServerCeiling) : m_FpsServerCeiling;
    uint32_t fps = (std::min)(m_FpsWanted, m_FpsCeiling);
    if (start.fps)
        fps = video::SmoothFps(width, height, std::clamp(start.fps, kMinSwitchFps, m_FpsCeiling));
    m_PendingFpsSwitch.reset();
    if (fps != m_FpsWanted)
        m_PendingFpsSwitch = PendingFramerateSwitch{fps, 0, false, {}};

    std::cerr << "[AVStreamer] Session starts at " << width << "x" << height << " " << fps << " fps (plan up to "
              << plan.ceilingWidth << "x" << plan.ceilingHeight << " " << m_FpsCeiling << " fps)\n";
}

// ── HDR10 per session ───────────────────────────────────────────────────────

void AVStreamer::EnableHdr(video::VideoEncodeEngine::Ptr hdrEncoder, video::VideoEncodeEngine::Ptr sdrEncoder,
                           DisplayHdrSetter setDisplayHdr)
{
    m_HdrEncoder = std::move(hdrEncoder);
    m_SdrEncoder = std::move(sdrEncoder);
    m_SetDisplayHdr = std::move(setDisplayHdr);
    m_HdrAvailable.store(m_HdrEncoder && m_SdrEncoder && m_SetDisplayHdr);
}

bool AVStreamer::OnDynamicRangeRequest(StreamID streamID, bool hdr10)
{
    if (streamID != DEFAULT_STREAM) return false;
    const bool wanted = hdr10 && m_HdrAvailable.load();
    m_HdrWanted.store(wanted);
    return wanted;
}

void AVStreamer::ApplyPendingDynamicRange()
{
    const bool hdr = m_HdrWanted.load();
    if (hdr == m_HdrActive || !m_VideoCapture || !m_VideoOutput || !m_SetDisplayHdr) return;

    const auto started = std::chrono::steady_clock::now();
    // If Windows refuses, the stream still switches: capture converts whatever
    // the desktop delivers, and the session has already negotiated its codec.
    if (!m_SetDisplayHdr(hdr))
        std::cerr << "[AVStreamer] Display did not turn HDR " << (hdr ? "on" : "off") << "\n";

    const auto apply = [this](bool enable) {
        m_VideoCapture->SetHdrOutput(enable);
        return RecreateCapture() && (enable
            ? m_VideoOutput->SwitchEncoderOnCaptureThread(m_HdrEncoder, video::PixelFormat::ABGR10,
                                                          video::HDRType::HDR10, 10)
            : m_VideoOutput->SwitchEncoderOnCaptureThread(m_SdrEncoder, video::PixelFormat::ARGB,
                                                          video::HDRType::NONE, 8));
    };
    if (apply(hdr))
    {
        m_HdrActive = hdr;
        std::cerr << "[AVStreamer] Streaming " << (hdr ? "HDR10 (HEVC Main10, BT.2020 PQ)" : "SDR") << ", switched in "
                  << std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::steady_clock::now() - started).count() << " ms\n";
        return;
    }

    std::cerr << "[AVStreamer] Switch to " << (hdr ? "HDR10" : "SDR") << " failed\n";
    if (hdr)
    {
        // Keep the VM playable: offer SDR only from now on.
        m_HdrAvailable.store(false);
        m_HdrWanted.store(false);
        m_SetDisplayHdr(false);
        apply(false);
    }
    else
        std::this_thread::sleep_for(std::chrono::milliseconds(500));   // retried by the capture loop
}

bool AVStreamer::ApplyResolutionLocked(uint32_t width, uint32_t height, uint32_t minHz, uint32_t& refreshHz)
{
    if (m_SetDisplayMode && !m_SetDisplayMode(width, height, minHz, refreshHz)) return false;

    if (m_VideoCapture)
    {
        m_VideoCapture->SetCaptureSize(width, height);
        if (!RecreateCapture()) return false;
    }

    return !m_VideoOutput || m_VideoOutput->ResizeOnCaptureThread(width, height);
}

void AVStreamer::ApplyPendingResolutionSwitch()
{
    PendingResolutionSwitch pending;
    uint32_t backWidth = 0, backHeight = 0;
    {
        std::lock_guard<std::mutex> lock(m_ResSwitchMutex);
        if (!m_PendingResSwitch) return;
        pending = std::move(*m_PendingResSwitch);
        m_PendingResSwitch.reset();
        m_ResSwitchApplying = true;
        backWidth = m_ResWidth;
        backHeight = m_ResHeight;
    }

    uint32_t minHz = 60;
    {
        std::lock_guard<std::mutex> lock(m_FpsSwitchMutex);
        if (m_FpsWanted != 0) minHz = m_FpsWanted;
    }

    uint32_t refreshHz = 0;
    const bool applied = ApplyResolutionLocked(pending.width, pending.height, minHz, refreshHz);
    if (!applied)
    {
        std::cerr << "[AVStreamer] Resolution switch to " << pending.width << "x" << pending.height
                  << " failed; restoring " << backWidth << "x" << backHeight << "\n";
        if (!ApplyResolutionLocked(backWidth, backHeight, minHz, refreshHz))
        {
            std::cerr << "[AVStreamer] Resolution rollback to " << backWidth << "x" << backHeight << " failed\n";
            // The encoder is back at the old size (or retrying there), so capture
            // must match it even when the display mode could not be restored.
            if (m_VideoCapture && (m_VideoCapture->GetWidth() != backWidth ||
                                   m_VideoCapture->GetHeight() != backHeight))
            {
                m_VideoCapture->SetCaptureSize(backWidth, backHeight);
                m_VideoCapture->RecreateSession();   // GrabFrame retries if this fails
            }
        }
    }
    // A size with a lower top refresh caps the frame rate; leaving it lifts that.
    ApplyFramerateForDisplay(refreshHz);

    transport_common::VideoModeState state;
    {
        std::lock_guard<std::mutex> lock(m_ResSwitchMutex);
        if (applied)
        {
            m_ResWidth = pending.width;
            m_ResHeight = pending.height;
        }
        m_ResSwitchApplying = false;
        state = VideoModeStateLocked();
    }
    state.result = !applied        ? transport_common::ResolutionSwitchResult::REJECTED_FAILED
                 : pending.clamped ? transport_common::ResolutionSwitchResult::CLAMPED
                                   : transport_common::ResolutionSwitchResult::APPLIED;
    state.sequence = pending.sequence;

    if (applied)
        std::cerr << "[AVStreamer] Resolution switch applied: " << pending.width << "x" << pending.height
                  << " at " << refreshHz << " Hz (seq " << pending.sequence << ")\n";
    if (pending.reply) pending.reply(state);
}

// ── VideoStatsCallback (AMD 1:1) ────────────────────────────────────────────

void AVStreamer::OnVideoStats(SessionHandle session, StreamID /*streamID*/, const ServerTransport::VideoStatsCallback::Stats& stats)
{
    bool subscribed = false;
    util::QoS::Ptr qos;
    {
        std::lock_guard<std::mutex> sessionsLock(m_VideoSessionsMutex);
        subscribed = m_SessionsVideo.find(session) != m_SessionsVideo.end();
        qos = m_QoS;
    }
    if (subscribed)
    {
        if (qos)
        {
            qos->UpdateSessionStats(session, stats.lastStatsTime, stats.receiverFramerate,
                                    stats.keyFrameReqCount, stats.avgSendTime, stats.decoderQueueDepth);
        }
        std::cerr << "[AVStreamer] Stats: full=" << stats.fullLatency << "ms, encoder=" << stats.encoderLatency
                  << "ms, network=" << stats.networkLatency << "ms, fps=" << stats.receiverFramerate << "\n";
    }
}

void AVStreamer::OnOriginPts(SessionHandle /*session*/, StreamID /*streamID*/, npts originPts)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    m_LastOriginPts = originPts;
    m_TimeOfLastOriginPts = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

// ── AudioSenderCallback (AMD 1:1) ───────────────────────────────────────────

void AVStreamer::OnAudioStreamSubscribed(SessionHandle session, StreamID streamID)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    if (streamID != DEFAULT_STREAM || !m_AudioTransmitterAdapter) return;

    m_SessionsAudio.emplace(session);
    bool newlyRegistered = m_AudioTransmitterAdapter->RegisterSession(session);
    if (newlyRegistered)
    {
        // AMD pattern: only send init and start audio capture if audio pipeline exists
        if (m_AudioOutput)
        {
            // Audio capture thread would start here (future: PulseAudio capture)
            m_AudioTransmitterAdapter->SendInitToSession(session);
        }
        std::cerr << "[AVStreamer] Session " << session << " registered for audio stream " << streamID << "\n";
    }
    else
    {
        std::cerr << "[AVStreamer] Session " << session << " already registered for audio stream " << streamID << "\n";
    }
}

void AVStreamer::OnAudioStreamUnsubscribed(SessionHandle session, StreamID streamID)
{
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (streamID != DEFAULT_STREAM || !m_AudioTransmitterAdapter) return;

        m_AudioTransmitterAdapter->UnregisterSession(session);
        m_SessionsAudio.erase(session);
        std::cerr << "[AVStreamer] Session " << session << " unsubscribed from audio stream " << streamID << "\n";
    }
    StopAudioCaptureIfNecessary();
}

void AVStreamer::OnReadyToReceiveAudio(SessionHandle session, StreamID streamID, InitID initID)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    if (streamID != DEFAULT_STREAM || !m_AudioTransmitterAdapter) return;

    // AMD pattern: update session's init ID
    m_AudioTransmitterAdapter->UpdateSession(session, initID);
    std::cerr << "[AVStreamer] Session " << session << " ready for audio, initID=" << initID << "\n";
}

void AVStreamer::OnAudioRequestInit(SessionHandle session, StreamID streamID)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    if (streamID != DEFAULT_STREAM || !m_AudioTransmitterAdapter) return;

    m_AudioTransmitterAdapter->SendInitToSession(session);
}

// ── QoSCallback (AMD 1:1) ───────────────────────────────────────────────────

void AVStreamer::OnQoSFpsChange(StreamID streamID, float newFps)
{
    std::cerr << "[AVStreamer] QoS: FPS change to " << newFps << "\n";
    OnFramerateChangeByQoS(newFps, streamID);
}

void AVStreamer::OnQoSBitrateChange(StreamID streamID, int64_t newBitrate)
{
    std::cerr << "[AVStreamer] QoS: Bitrate change to " << (newBitrate / 1000000) << " Mbps\n";
    OnBitrateChangeByQoS(newBitrate, streamID);
}

void AVStreamer::OnQoSPanic(StreamID streamID, util::QoS::QoSPanic reason)
{
    std::cerr << "[AVStreamer] QoS: PANIC, reason=" << static_cast<int>(reason) << "\n";
}

void AVStreamer::OnQoSPanicEnded(StreamID streamID)
{
    std::cerr << "[AVStreamer] QoS: Panic ended\n";
}

void AVStreamer::OnBitrateChangeByQoS(int64_t bitrate, StreamID streamID)
{
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (streamID != DEFAULT_STREAM || !m_VideoOutput) return;
        m_VideoOutput->SetBitrate(static_cast<uint32_t>(bitrate));
    }
    std::cerr << "[AVStreamer] QoS set bitrate to " << (bitrate / 1000000) << " Mbps\n";
}

void AVStreamer::OnFramerateChangeByQoS(float framerate, StreamID streamID)
{
    float applied = 0.0f;
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (streamID != DEFAULT_STREAM || !m_VideoOutput) return;

        // AMD sets AMF_DISPLAYCAPTURE_FRAMERATE here; DXGI/NvFBC capture has no rate
        // property, so the reduction is a submit gate in CaptureVideo().
        applied = ApplyReducedFramerate(framerate);
    }
    std::cerr << "[AVStreamer] QoS framerate " << framerate << " -> " << applied << " fps\n";
}

// ── Video Capture (AMD: CaptureVideo + VideoCaptureThread::Run) ─────────────

void AVStreamer::CaptureVideo()
{
    if (!m_VideoCapture || !m_VideoOutput) return;

    // GAP 13: AMD 1:1 — capture lastOriginPts before grab, same as AMD's CaptureVideo().
    // AMD: `int64_t lastOriginPts = m_LastOriginPts;`
    //      `int64_t timeOfLastOriginPts = m_TimeOfLastOriginPts;`
    // These are used for client-side timestamp calibration.
    npts lastOriginPts = m_LastOriginPts;
    npts timeOfLastOriginPts = m_TimeOfLastOriginPts;

    video::NvFBCCapture::FrameInfo frameInfo;

    // DIAGNOSTIC (video stall audit): trace the first ~12 capture ticks and then
    // periodically, so we can see EXACTLY where the loop stops after frame #1
    // (grab failed? not new? skipped? submit failed?). Throttled to avoid flooding.
    static std::atomic<uint64_t> s_capTick{0};
    const uint64_t capTick = s_capTick.fetch_add(1);
    const bool capTrace = (capTick < 12) || (capTick % 300 == 0);

    auto captureStart = std::chrono::steady_clock::now();
    bool grabbed = m_VideoCapture->GrabFrame(frameInfo);
    if (capTrace)
        std::cerr << "[AVStreamer] CaptureVideo tick=" << capTick
                  << " grabbed=" << (grabbed ? 1 : 0)
                  << " isNew=" << (grabbed ? (frameInfo.isNewFrame ? 1 : 0) : -1) << "\n";
    if (!grabbed)
    {
        // Count grab failures so the log shows if GrabFrame stops returning frames
        // (e.g. DXGI duplication is mid-recreate after ACCESS_LOST and re-emit is
        // momentarily unavailable).
        static std::atomic<uint64_t> s_grabFail{0};
        uint64_t gf = s_grabFail.fetch_add(1);
        if (gf < 5 || (gf % 120) == 0)
            std::cerr << "[AVStreamer] CaptureVideo GrabFrame returned NO frame x"
                      << (gf + 1) << " (capture starved)\n";
        // FIX: Reduced sleep from 1ms to 100μs. At 60fps (16.67ms frame interval),
        // a 1ms sleep causes up to 6% frame timing jitter. NvFBC's push model
        // returns immediately when no new frame is ready, so we just need a brief
        // yield to avoid busy-spinning. 100μs gives the GPU time to present the
        // next frame without adding significant latency.
        std::this_thread::sleep_for(std::chrono::microseconds(100));
        return;
    }

    if (!frameInfo.isNewFrame)
    {
        return;
    }

    // ── Latency Budget Controller: report capture time ───────────────────
    // Feed the measured capture duration to the controller for budget math.
    if (m_LatencyController)
    {
        auto captureEnd = std::chrono::steady_clock::now();
        int64_t captureTimeUs = std::chrono::duration_cast<std::chrono::microseconds>(
            captureEnd - captureStart).count();
        m_LatencyController->OnCaptureComplete(captureTimeUs);
    }

    // ── BUG 1 FIX: Frame skipping for NvFBC push model ──────────────────
    // AMD calls videoCapture->SetProperty(AMF_DISPLAYCAPTURE_FRAMERATE, ...)
    // to slow down capture. NvFBC push model (bPushModel=TRUE) ignores
    // dwSamplingRateMs — capture rate is driven by display refresh rate.
    // There is NO NvFBC API to set capture framerate with push model enabled.
    //
    // When a QoS/receiver target is below the capture rate, submit on a fixed
    // schedule of target-period slots. A minimum interval since the last
    // submit cannot do this: it only passes whole capture periods, so 144 fps
    // capture gated to 60 kept every third frame (48 fps). Slots advance by
    // exactly one period, so the average matches the target; a frame may land
    // up to a quarter period early so equal rates never drop on jitter.
    {
        const float targetFps = m_TargetCaptureFps.load(std::memory_order_relaxed);
        if (targetFps > 0.0f)
        {
            using clock = std::chrono::steady_clock;
            const auto period = std::chrono::duration_cast<clock::duration>(
                std::chrono::duration<double>(1.0 / targetFps));
            const auto now = clock::now();
            if (m_NextSubmitSlot != clock::time_point{} && now + period / 4 < m_NextSubmitSlot)
            {
                if (capTrace)
                    std::cerr << "[AVStreamer] CaptureVideo tick=" << capTick
                              << " SKIPPED (targetFps=" << targetFps << ")\n";
                return;
            }
            // Behind by more than a period (stall, or the gate was just enabled):
            // restart the schedule instead of bursting to catch up.
            m_NextSubmitSlot = (m_NextSubmitSlot == clock::time_point{} || now > m_NextSubmitSlot + period)
                ? now + period
                : m_NextSubmitSlot + period;
        }
        else
        {
            m_NextSubmitSlot = {};
        }
    }

    CUdeviceptr nvfbcPtr = frameInfo.cudaPtr;
    uint32_t captureW = frameInfo.width;
    uint32_t captureH = frameInfo.height;
    npts timestamp = static_cast<npts>(frameInfo.timestampUs);

    // ── BUG 2 FIX: TimestampCalibrator (AMD 1:1) ────────────────────────
    // AMD: m_TimestampCalibrator.SubmitVideo(frame) before SubmitInput().
    // Synchronizes video timestamp to audio clock for A/V sync.
    // Currently a stub (no-op) until audio capture is implemented,
    // but the call site must exist for 1:1 structural match.
    m_TimestampCalibrator.SubmitVideo(timestamp);

    // NvFBC NV12 CUDA buffer copy.
    //
    // VERIFIED from working nvfbc_cuda_capture.cpp (the implementation that
    // actually runs on the production VM without corruption):
    //   - NvFBC NV12 CUDA buffers are TIGHTLY PACKED (pitch == width)
    //   - The working code uses flat cuMemcpy(dst, src, dwByteSize)
    //   - The working code registers with NVENC using pitch = width
    //   - The working code encodes with inputPitch = width
    //
    // VERIFIED from NVIDIA's NvFBCToGLEnc.c reference sample:
    //   - registerParams.pitch = frameSize.w (width, not GPU-aligned)
    //   - encParams.inputPitch = frameSize.w (width, not GPU-aligned)
    //
    // NvFBC performs post-processing when converting from native BGRA to NV12
    // (see NvFBC.h "Post Processing" section). The post-processed NV12 output
    // is tightly packed with pitch == width. There is NO GPU alignment padding.
    //
    // The previous 2D cuMemcpy2D approach assumed NvFBC might use GPU-aligned
    // pitch (e.g., 2048 for 1920 width). This was incorrect — NvFBC NV12
    // output is always tightly packed after post-processing.
    //
    // Use flat cuMemcpy matching the working implementation exactly.

    // ── Phase 1 zero-copy: encode directly from the capture's own stable CUDA
    // buffer (info.cudaPtr == NvFBCCaptureWin's persistent linearBuffer on
    // Windows / NvFBC owned buffer on Linux), skipping the copy into
    // m_OwnedCudaBuffer. The encoder registers this pointer with NVENC. In sync
    // single-thread mode the buffer is fully consumed by NVENC before the next
    // GrabFrame overwrites it, so no extra synchronization is required.
    CUdeviceptr encodeSrc = nvfbcPtr;

    if (!m_ZeroCopyInput)
    {
        // Use dwByteSize from NvFBC if available, otherwise compute NV12 size
        size_t copySize = frameInfo.byteSize;
        if (copySize == 0)
        {
            copySize = static_cast<size_t>(captureW) * captureH * 3 / 2;  // NV12
        }

        // Copy NvFBC buffer to our owned buffer (NvFBC buffer only valid until next grab)
        // CUDA context is current from VideoCaptureThreadFunc's cuCtxPushCurrent.
        // Reallocate if needed
        if (copySize > m_OwnedCudaBufferSize)
        {
            if (m_OwnedCudaBuffer != 0)
            {
                cuMemFree(m_OwnedCudaBuffer);
            }
            CUresult res = cuMemAlloc(&m_OwnedCudaBuffer, copySize);
            if (res != CUDA_SUCCESS)
            {
                m_OwnedCudaBuffer = 0;
                m_OwnedCudaBufferSize = 0;
                return;
            }
            m_OwnedCudaBufferSize = copySize;
        }

        // Flat device-to-device copy — matching working nvfbc_cuda_capture.cpp exactly.
        // NvFBC NV12 CUDA buffers are tightly packed (pitch == width), so a flat
        // copy of dwByteSize bytes correctly transfers both luma and chroma planes.
        if (cuMemcpy(m_OwnedCudaBuffer, nvfbcPtr, copySize) != CUDA_SUCCESS)
        {
            return;
        }

        encodeSrc = m_OwnedCudaBuffer;
    }

    // Submit to encoder pipeline.
    // The owned buffer is linear (allocated with cuMemAlloc, tightly packed).
    //
    // The row pitch comes from the capture component (FrameInfo.pitch), which
    // each platform backend fills correctly for its delivered pixel format:
    //   - Linux NvFBC : NV12, tightly packed, pitch == width (1 byte/px luma).
    //     VERIFIED from working nvfbc_cuda_capture.cpp (reg.pitch = width) and
    //     NVIDIA NvFBCToGLEnc.c (registerParams.pitch = frameSize.w).
    //   - Windows DXGI Desktop Duplication : BGRA, pitch == width * 4
    //     (NV_ENC_BUFFER_FORMAT_ARGB, 4 bytes/px) per NVIDIA AppEncD3D11.
    //
    // Using FrameInfo.pitch (rather than hardcoding width) keeps the encoder's
    // NvEncRegisterResource/EncodePicture pitch correct for both formats.
    uint32_t pitch = (frameInfo.pitch != 0) ? frameInfo.pitch : captureW;

    // GAP 13: AMD 1:1 — pass lastOriginPts and timeOfLastOriginPts to encoder.
    // AMD: m_VideoOutput->SubmitInput(frame, lastOriginPts, timeOfLastOriginPts)
    // These are used by the client for timestamp calibration (round-trip latency).
    // Our SubmitCapturedFrame takes (ptr, pitch, timestamp) — the origin PTS
    // values are stored on the MonoscopicVideoOutput for the transport layer.
    (void)lastOriginPts;
    (void)timeOfLastOriginPts;

    auto encodeStart = std::chrono::steady_clock::now();
    bool submitted = m_VideoOutput->SubmitCapturedFrame(encodeSrc, pitch, timestamp);
    if (capTrace)
        std::cerr << "[AVStreamer] CaptureVideo tick=" << capTick
                  << " SUBMITTED to encoder, sendResult=" << (submitted ? 1 : 0) << "\n";

    // ── Latency Budget Controller: report encode time ────────────────────
    // Feed the measured encode duration and frame size to the controller.
    if (m_LatencyController)
    {
        auto encodeEnd = std::chrono::steady_clock::now();
        int64_t encodeTimeUs = std::chrono::duration_cast<std::chrono::microseconds>(
            encodeEnd - encodeStart).count();
        // Frame size from the encoder — approximate from the captured frame size
        // (actual encoded size is smaller, but the controller uses EWMA so it
        // converges). copySize is scoped to the non-zero-copy branch above, so
        // derive the size here from FrameInfo (valid on both the zero-copy and
        // copy paths): byteSize when the backend reports it, else NV12 size.
        int64_t frameSizeBytes = static_cast<int64_t>(
            frameInfo.byteSize ? frameInfo.byteSize
                               : (static_cast<size_t>(captureW) * captureH * 3 / 2));
        m_LatencyController->OnEncodeComplete(encodeTimeUs, frameSizeBytes);
    }
}

void AVStreamer::VideoCaptureThreadFunc()
{
    std::cerr << "[AVStreamer] Video capture thread started (NVENC thread)\n";

    // Frame-stability fix (flag-gated, default OFF): raise this thread's priority
    // so the capture→encode→send loop hits its 1/fps deadline even when the game
    // saturates the VM's vCPUs. See ApplyCaptureThreadPriorityIfEnabled() above.
    ApplyCaptureThreadPriorityIfEnabled();

    // NvFBC two-phase init: bind context + create capture session on this thread.
    // LoadAndCheckStatus was called on the main thread, which created the handle
    // and released the NvFBC context. Now we bind it here and finish setup.
    //
    // CUDA context must be current for NvFBC CUDA setup (nvFBCToCudaSetUp
    // registers an OpenGL buffer as a CUDA resource, which requires the
    // CUDA context to be current). Push it before InitOnCaptureThread.
    cuCtxPushCurrent(m_CudaCtx);

    if (m_VideoCapture)
    {
        bool captureReady = m_VideoCapture->InitOnCaptureThread();
#ifdef _WIN32
        // Duplication can be unavailable for longer than InitOnCaptureThread waits
        // (logon, topology change). Nothing restarts this thread, so keep trying.
        while (!captureReady)
        {
            // Drop partial state; BindContext refuses a retry without the release.
            m_VideoCapture->DestroySessionKeepHandle();
            m_VideoCapture->ReleaseContext();
            for (int i = 0; i < 10 && !m_VideoCaptureStopRequested.load(); ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (m_VideoCaptureStopRequested.load()) break;
            captureReady = m_VideoCapture->InitOnCaptureThread();
        }
#endif
        if (!captureReady)
        {
            std::cerr << "[AVStreamer] NvFBC InitOnCaptureThread FAILED\n";
            CUcontext dummy;
            cuCtxPopCurrent(&dummy);
            m_VideoCaptureRunning.store(false);
            return;
        }
        std::cerr << "[AVStreamer] NvFBC capture session created on capture thread\n";
    }
    // FIX: Removed duplicate cuCtxPushCurrent. The context is already current
    // from the push above. Pushing it again without a matching pop causes the
    // CUDA context stack to grow on every capture thread restart, eventually
    // leading to CUDA_ERROR_INVALID_CONTEXT after a few client reconnections.
    // The NVENC deferred init in MonoscopicVideoOutput::InitEncoderOnCaptureThread()
    // uses the same context that's already current on this thread.

    // With nobody subscribed, encoding only burns GPU, NVENC and CPU time.
    // The duplication, pointer state and NVENC session stay alive so a viewer
    // still gets video at once: the transport subscribes a session before its
    // offer is generated, and OnReadyToReceiveVideo forces the first IDR.
    // Idling waits for NVENC init, whose SPS/PPS the offer needs.
    constexpr auto kIdleDesktopRefresh = std::chrono::milliseconds(250);
    bool idle = false;

    while (!m_VideoCaptureStopRequested.load())
    {
        ApplyPendingDynamicRange();
        ApplyPendingFramerateSwitch();
        ApplyPendingResolutionSwitch();

        if (m_VideoViewers.load() == 0 && m_VideoOutput && m_VideoOutput->IsInitialized())
        {
            if (!idle)
            {
                idle = true;
                std::cerr << "[AVStreamer] No viewers: encoding paused, desktop refreshed every "
                          << kIdleDesktopRefresh.count() << " ms\n";
            }
            video::NvFBCCapture::FrameInfo idleFrame;
            if (m_VideoCapture) m_VideoCapture->GrabFrame(idleFrame);
            std::this_thread::sleep_for(kIdleDesktopRefresh);
            continue;
        }
        if (idle)
        {
            idle = false;
            std::cerr << "[AVStreamer] Viewer subscribed: encoding resumed\n";
        }

        CaptureVideo();

        // ── HEARTBEAT (unthrottled, every 60 loop iterations) ───────────────
        // Definitive proof of whether the capture/encode loop is alive. If this
        // stops incrementing in the log, the loop is blocked inside CaptureVideo
        // (GrabFrame / cuMemcpy / NVENC SubmitFrame|GetEncodedFrame). If it keeps
        // incrementing but no frames are encoded, GrabFrame is returning no frame.
        {
            static std::atomic<uint64_t> s_hb{0};
            uint64_t hb = s_hb.fetch_add(1);
            if ((hb % 60) == 0)
                std::cerr << "[AVStreamer] capture-loop heartbeat iter=" << hb << "\n";
        }
        // ── Frame pacing: SINGLE pacer, Sunshine 1:1 ─────────────────────
        // There is intentionally NO sleep here. Pacing is done in exactly ONE
        // place — NvFBCCapture::GrabFrame — which blocks on the DXGI Desktop
        // Duplication AcquireNextFrame(timeout) (the display-refresh pacer, like
        // Sunshine's duplication_t::next_frame) and then sleeps to a deadline-
        // based high-precision waitable timer (Sunshine win32_high_precision_timer)
        // so each captured frame lands on an exact 1/fps boundary.
        //
        // The previous "Latency Budget Controller" sleep here was a SECOND pacer
        // stacked on top of GrabFrame's pacer: GrabFrame already paced one full
        // frame period (~16.6ms @60), then this block slept another ~13ms, so the
        // real loop period was ~30ms ≈ 33fps (measured). Sunshine uses no such
        // secondary controller — and Moonlight/Sunshine bug reports (#1998, #1096)
        // confirm any extra frame-limiting on top of capture pacing causes
        // micro-stutter and added input latency. Removing it restores a steady
        // 60fps driven solely by GrabFrame's deadline timer.
        //
        // OnCaptureComplete/OnEncodeComplete above still feed measurements for
        // diagnostics/QoS stats, but the controller no longer gates the loop.
    }

    // Pop CUDA context before thread exit
    CUcontext dummy;
    cuCtxPopCurrent(&dummy);

    // ── Sunshine 1:1: capture thread only exits on server shutdown (Terminate).
    // NvFBC session stays alive for the entire server lifetime — no
    // Destroy/Recreate churn between client connections.
    // DestroySessionKeepHandle + ReleaseContext are called in Terminate().

    m_VideoCaptureRunning.store(false);
    std::cerr << "[AVStreamer] Video capture thread exiting (server shutdown)\n";
}

// ── Capture self-test (no WebRTC client) ────────────────────────────────────
//
// Drives the EXACT production path for `seconds` on a CUDA-bound thread:
//   InitOnCaptureThread (DXGI Desktop Duplication on the NVIDIA vGPU display)
//   -> GrabFrame loop -> SubmitCapturedFrame (NVENC encode).
// Reports captured/encoded counts and measured FPS. This is what proves the
// NvFBC(DXGI)->NVENC pipeline produces real frames end to end.
AVStreamer::SelfTestResult AVStreamer::RunCaptureSelfTest(double seconds, const std::string& recordPath)
{
    SelfTestResult r;
    if (!m_VideoCapture || !m_VideoOutput || !m_CudaCtx)
    {
        r.note = "missing capture/output/cudaCtx";
        return r;
    }

    // Init() already started the persistent capture thread. Capture and NVENC
    // belong to one thread at a time, so stop it before driving them from here.
    m_VideoCaptureStopRequested.store(true);
    if (m_VideoCaptureThread.joinable())
    {
        m_VideoCaptureThread.join();
    }

    std::atomic<bool> done{false};
    std::atomic<uint32_t> encoded{0};
    SelfTestResult* pr = &r;

    std::thread th([this, seconds, recordPath, &done, &encoded, pr]() {
        // Bind CUDA context on this thread (same as VideoCaptureThreadFunc).
        cuCtxPushCurrent(m_CudaCtx);

        if (!m_VideoCapture->InitOnCaptureThread())
        {
            pr->note = "InitOnCaptureThread FAILED (no NVIDIA display attached? "
                       "force-EDID virtual plug + interactive session required)";
            CUcontext dummy; cuCtxPopCurrent(&dummy);
            done.store(true);
            return;
        }

        // Optional: record the encoded NVENC bitstream to a file (zero extra
        // GPU copy — passive tee of host-resident encoded bytes).
        if (!recordPath.empty())
        {
            if (m_VideoOutput->EnableRecording(recordPath))
                pr->recordPath = recordPath;
        }

        const uint32_t startGrabs = m_VideoCapture->GetFrameCount();
        const auto t0 = std::chrono::steady_clock::now();
        const auto deadline = t0 + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                       std::chrono::duration<double>(seconds));

        while (std::chrono::steady_clock::now() < deadline)
        {
            video::NvFBCCapture::FrameInfo fi;
            if (!m_VideoCapture->GrabFrame(fi))
            {
                std::this_thread::sleep_for(std::chrono::microseconds(200));
                continue;
            }
            // Feed the captured CUDA frame straight into NVENC (production path).
            if (m_VideoOutput->SubmitCapturedFrame(fi.cudaPtr, fi.pitch,
                                                   static_cast<npts>(fi.timestampUs)))
            {
                encoded.fetch_add(1);
            }
        }

        const auto t1 = std::chrono::steady_clock::now();
        pr->seconds        = std::chrono::duration<double>(t1 - t0).count();
        pr->framesCaptured = m_VideoCapture->GetFrameCount() - startGrabs;
        pr->framesEncoded  = encoded.load();
        pr->width          = m_VideoCapture->GetWidth();
        pr->height         = m_VideoCapture->GetHeight();
        pr->sessionRecreations = m_VideoCapture->GetSessionRecreations();

        m_VideoOutput->StopRecording();
        m_VideoCapture->DestroySessionKeepHandle();
        m_VideoCapture->ReleaseContext();
        CUcontext dummy; cuCtxPopCurrent(&dummy);
        done.store(true);
    });
    th.join();

    if (r.seconds > 0.0)
    {
        r.captureFps = r.framesCaptured / r.seconds;
        r.encodeFps  = r.framesEncoded  / r.seconds;
    }
    r.ok = (r.framesCaptured > 0 && r.framesEncoded > 0);
    return r;
}

} // namespace nsdk

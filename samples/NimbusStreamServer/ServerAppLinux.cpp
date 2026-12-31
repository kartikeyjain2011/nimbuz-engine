// MIT License — Copyright (c) 2025 NimbusPlay
//
// ServerAppLinux — Linux platform: NvFBC + CUDA + NVENC + uinput
//
// AMD ref: samples/RemoteDesktopServer/RemoteDesktopServerLinux.cpp
// AMD pattern (followed 1:1):
//   - OnAppInit: X11 display + CUDA context (AMD: Vulkan + AMFContext)
//   - InitVideoCapture: NvFBC session (AMD: AMFDisplayCapture component)
//   - InitVideoCodec: concrete NVENC encoder (AMD: GPUEncoderH264/HEVC/AV1)
//   - InitStreamer: create adapters, output, QoS, init AVStreamer (AMD: exact same)
//   - InitControllers: uinput injectors (AMD: MouseControllerLnx, KeyboardControllerLnx, etc.)
//   - NO capture thread here — that lives in AVStreamer (AMD pattern)

#ifndef _WIN32

#include "ServerAppLinux.h"

#include "sdk/video/NvFBCCapture.h"
#include "sdk/video/encoders/NvencH264Encoder.h"
#include "sdk/video/encoders/NvencHEVCEncoder.h"
#include "sdk/video/encoders/NvencAV1Encoder.h"
#include "sdk/audio/linux/ALSADirectCapture.h"
#include "sdk/audio/encoders/OpusEncoder.h"
#include "sdk/controllers/server/lnx/UinputMouseInjector.h"
#include "sdk/controllers/server/lnx/UinputKeyboardInjector.h"
#include "sdk/controllers/server/lnx/UinputGamepadInjector.h"
#ifdef NSDK_USE_INPUTTINO
#include "sdk/controllers/server/lnx/InputtinoGamepadInjector.h"
#endif
#include "sdk/transports/transport-webrtc/WebRTCServerTransportImpl.h"
#include "sdk/util/latency/LatencyBudgetController.h"

#include <iostream>
#include <algorithm>
#include <csignal>
#include <cstring>
#include <thread>
#include <chrono>
#include <unistd.h>

namespace nsdk
{

using namespace transport_common;

std::atomic<bool> ServerAppLinux::s_signalReceived{false};

void ServerAppLinux::SignalHandler(int signum)
{
    const char* sigName = (signum == SIGINT) ? "SIGINT" : "SIGTERM";
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-result"
    write(STDERR_FILENO, "[NimbusStreamServer] Signal: ", 29);
    write(STDERR_FILENO, sigName, strlen(sigName));
    write(STDERR_FILENO, "\n", 1);
#pragma GCC diagnostic pop
    s_signalReceived.store(true);
}

ServerAppLinux::ServerAppLinux() {}

ServerAppLinux::~ServerAppLinux()
{
    Terminate();
}

// ── OnAppInit (AMD: InitVulkan + AMFContext) ─────────────────────────────────

bool ServerAppLinux::OnAppInit()
{
    if (!ServerApp::OnAppInit()) return false;

    struct sigaction sa = {};
    sa.sa_handler = SignalHandler;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);

    if (!InitX11Display()) return false;
    if (!InitCUDA()) return false;

    return true;
}

void ServerAppLinux::OnAppTerminate()
{
    TerminateAudioCapture();
    TerminateVideoCapture();
    TerminateCUDA();
    TerminateX11Display();
    ServerApp::OnAppTerminate();
}

// ── X11 Display ──────────────────────────────────────────────────────────────

bool ServerAppLinux::InitX11Display()
{
    const char* displayEnv = getenv("DISPLAY");
    if (!displayEnv || displayEnv[0] == '\0')
    {
        // No DISPLAY set — this is valid for NvFBC DIRECT mode.
        // Per NvFBC.h: "If the X display is not specified, NvFBC will use
        // the DIRECT backend" which captures Vulkan apps by PID via DBus.
        // Per NVIDIA Capture SDK: "Works on X11, Wayland, and Vulkan
        // direct-to-display."
        std::cerr << "[NimbusStreamServer] DISPLAY not set — using NvFBC DIRECT mode "
                  << "(no X11 required, captures Vulkan app by PID via DBus)\n";
        m_display = nullptr;
        return true;  // Not an error — DIRECT mode doesn't need X11
    }

    m_display = XOpenDisplay(nullptr);
    if (!m_display)
    {
        std::cerr << "[NimbusStreamServer] Cannot open X11 display\n";
        return false;
    }

    std::cerr << "[NimbusStreamServer] X11 display: " << DisplayString(m_display) << "\n";
    return true;
}

void ServerAppLinux::TerminateX11Display()
{
    if (m_display) { XCloseDisplay(m_display); m_display = nullptr; }
}

// ── CUDA Context ─────────────────────────────────────────────────────────────

bool ServerAppLinux::InitCUDA()
{
    CUresult res = cuInit(0);
    if (res != CUDA_SUCCESS)
    {
        const char* err = nullptr; cuGetErrorString(res, &err);
        std::cerr << "[NimbusStreamServer] cuInit failed: " << (err ? err : "?") << "\n";
        return false;
    }

    int deviceCount = 0;
    cuDeviceGetCount(&deviceCount);
    if (deviceCount == 0) { std::cerr << "[NimbusStreamServer] No CUDA devices\n"; return false; }

    CUdevice device;
    cuDeviceGet(&device, m_cudaDevice);

    char name[256] = {};
    cuDeviceGetName(name, sizeof(name), device);
    size_t mem = 0; cuDeviceTotalMem(&mem, device);
    int major = 0, minor = 0;
    cuDeviceGetAttribute(&major, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR, device);
    cuDeviceGetAttribute(&minor, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR, device);
    std::cerr << "[NimbusStreamServer] GPU " << m_cudaDevice << ": " << name
              << " (SM " << major << "." << minor << ", " << (mem / (1024*1024)) << " MB)\n";

    res = cuCtxCreate(&m_cudaContext, CU_CTX_SCHED_BLOCKING_SYNC, device);
    if (res != CUDA_SUCCESS)
    {
        const char* err = nullptr; cuGetErrorString(res, &err);
        std::cerr << "[NimbusStreamServer] cuCtxCreate failed: " << (err ? err : "?") << "\n";
        return false;
    }

    CUcontext dummy; cuCtxPopCurrent(&dummy);  // Float the context
    std::cerr << "[NimbusStreamServer] CUDA context created (floating)\n";
    return true;
}

void ServerAppLinux::TerminateCUDA()
{
    if (m_cudaContext) { cuCtxDestroy(m_cudaContext); m_cudaContext = nullptr; }
}

// ── InitVideoCapture (AMD: AMFDisplayCapture → NvFBC) ────────────────────────

bool ServerAppLinux::InitVideoCapture()
{
    if (!ServerApp::InitVideoCapture()) return false;
    if (!m_cudaContext) return false;

    // Per NVIDIA NvFBC docs: CUDA context must be current on calling thread
    // for nvFBCCreateHandle. Push it, init NvFBC, then pop back to floating.
    CUresult cuRes = cuCtxPushCurrent(m_cudaContext);
    if (cuRes != CUDA_SUCCESS)
    {
        std::cerr << "[NimbusStreamServer] cuCtxPushCurrent failed: " << cuRes << "\n";
        return false;
    }

    m_nvfbcCapture = std::make_unique<video::NvFBCCapture>(m_cudaContext);

    // Configure NvFBC backend and target PID for DIRECT capture mode.
    // Per NvFBC.h: NVFBC_BACKEND_DIRECT (3) captures any Vulkan app by PID.
    // Per NVIDIA Capture SDK: "Works on X11, Wayland, and Vulkan direct-to-display."
    // When --target-pid is set and no DISPLAY, use DIRECT backend.
    if (m_config.targetPid != 0)
    {
        m_nvfbcCapture->SetTargetPid(static_cast<uint32_t>(m_config.targetPid));
        m_nvfbcCapture->SetBackend(3);  // NVFBC_BACKEND_DIRECT
        std::cerr << "[NimbusStreamServer] NvFBC DIRECT mode: targeting PID "
                  << m_config.targetPid << " (gamescope Vulkan compositor)\n";
    }
    else if (!m_display)
    {
        // No DISPLAY and no target PID — force DIRECT backend (auto-detect)
        m_nvfbcCapture->SetBackend(3);  // NVFBC_BACKEND_DIRECT
        std::cerr << "[NimbusStreamServer] NvFBC DIRECT mode: no DISPLAY, no PID "
                  << "(will auto-detect fullscreen Vulkan app)\n";
    }

    // Two-phase init: LoadAndCheckStatus on main thread (creates handle,
    // releases NvFBC context), then InitOnCaptureThread from AVStreamer's
    // capture thread (binds context, creates session, sets up CUDA capture).
    //
    // Per NvFBC.h: "If an application needs to use an FBC handle from a
    // different thread, it must first unbind the context from the current
    // thread using NvFBCReleaseContext, then bind it to the new thread
    // using NvFBCBindContext."
    if (!m_nvfbcCapture->LoadAndCheckStatus(
            static_cast<uint32_t>(m_config.resolutionW),
            static_cast<uint32_t>(m_config.resolutionH),
            static_cast<uint32_t>(m_config.fps)))
    {
        std::cerr << "[NimbusStreamServer] NvFBC Init failed\n";
        m_nvfbcCapture.reset();
        CUcontext dummy; cuCtxPopCurrent(&dummy);
        return false;
    }

    // Pop context back to floating after NvFBC is set up
    CUcontext dummy; cuCtxPopCurrent(&dummy);

    std::cerr << "[NimbusStreamServer] NvFBC capture: "
              << m_nvfbcCapture->GetWidth() << "x" << m_nvfbcCapture->GetHeight()
              << " @ " << m_config.fps << " fps\n";
    return true;
}

void ServerAppLinux::TerminateVideoCapture()
{
    if (m_nvfbcCapture) { m_nvfbcCapture->Terminate(); m_nvfbcCapture.reset(); }
}

// ── InitVideoCodec (AMD: GPUEncoderH264/HEVC/AV1 → NvencH264/HEVC/AV1) ─────

bool ServerAppLinux::InitVideoCodec()
{
    if (!ServerApp::InitVideoCodec()) return false;
    if (!m_cudaContext) return false;

    std::string codec = m_config.videoCodec;
    std::transform(codec.begin(), codec.end(), codec.begin(), [](unsigned char c) { return std::tolower(c); });

    // AMD pattern: create concrete encoder based on codec string
    if (codec == "h264" || codec == "avc")
    {
        // ServerApp::InitVideoCodec has already rejected anything above H.264's
        // 4096x4096 NVENC ceiling, so the encoder is never silently swapped for
        // one the client did not negotiate in its SDP.
        m_videoEncoder = std::make_shared<video::NvencH264Encoder>(m_cudaContext);
    }
    else if (codec == "av1")
        m_videoEncoder = std::make_shared<video::NvencAV1Encoder>(m_cudaContext);
    else
        m_videoEncoder = std::make_shared<video::NvencHEVCEncoder>(m_cudaContext);

    m_videoStreamDescriptor.SetCodec(m_videoEncoder->GetCodecName());
    m_videoStreamDescriptor.SetResolution(NConstructSize(m_config.resolutionW, m_config.resolutionH));
    m_videoStreamDescriptor.SetBitrate(static_cast<int32_t>(m_config.videoBitrate));

    std::cerr << "[NimbusStreamServer] NVENC encoder: " << m_videoEncoder->GetCodecName()
              << " " << m_config.resolutionW << "x" << m_config.resolutionH
              << " @ " << m_config.fps << " fps, "
              << (m_config.videoBitrate / 1000000) << " Mbps\n";
    return true;
}

void ServerAppLinux::TerminateVideoCodec()
{
    ServerApp::TerminateVideoCodec();
}

// ── InitStreamer (AMD 1:1: create adapters, output, QoS, init AVStreamer) ────

bool ServerAppLinux::InitStreamer()
{
    if (!m_nvfbcCapture || !m_videoEncoder || !m_transport || !m_avStreamer)
    {
        std::cerr << "[NimbusStreamServer] Cannot init streamer: missing components\n";
        return false;
    }

    // AMD pattern: create QoS if enabled
    bool enableQoSBitrate = m_config.qosAdjustBitrate;
    bool enableQoSFramerate = m_config.qosAdjustFramerate;

    if (enableQoSBitrate || enableQoSFramerate)
    {
        m_qos = std::make_shared<util::QoS>(m_avStreamer.get(), DEFAULT_STREAM);
    }

    // AMD pattern: create video transmitter adapter with QoS (3-arg constructor)
    m_videoTransmitterAdapter = std::make_shared<video::VideoTransmitterAdapter>(
        m_transport, DEFAULT_STREAM, m_qos);

    // AMD pattern: create MonoscopicVideoOutput with adapter + encoder + capture
    m_videoOutput = std::make_unique<video::MonoscopicVideoOutput>(
        *m_videoTransmitterAdapter, m_videoEncoder, m_nvfbcCapture.get());

    // AMD pattern: create audio transmitter adapter (no QoS for audio)
    m_audioTransmitterAdapter = std::make_shared<audio::TransmitterAdapter>(
        m_transport, DEFAULT_STREAM);

    // AMD pattern: create AudioOutput with adapter + encoder
    if (m_audioEncoder)
    {
        m_audioOutput = std::make_shared<audio::AudioOutput>(
            *m_audioTransmitterAdapter, m_audioEncoder);
    }

    // Build encoder config
    const char* codecID = m_videoEncoder->GetCodecName();
    video::EncoderConfig encConfig;
    encConfig.width             = static_cast<uint32_t>(m_config.resolutionW);
    encConfig.height            = static_cast<uint32_t>(m_config.resolutionH);

    // maxWidth/maxHeight = encode resolution. No dynamic resize on 6GB vGPU.
    encConfig.maxWidth          = static_cast<uint32_t>(m_config.resolutionW);
    encConfig.maxHeight         = static_cast<uint32_t>(m_config.resolutionH);
    encConfig.frameRateNum      = static_cast<uint32_t>(m_config.fps);
    encConfig.frameRateDen      = 1;
    encConfig.codec             = codecID;
    // NVENC preset selection for cloud gaming streaming:
    // Per NVIDIA NVENC PG §3.4 and App Note (Ada, HEVC CBR LL):
    //   P1: 1134 fps | P3: 529 fps | P4: ~494 fps | P7: 464 fps
    //
    // P4 provides significantly better quality per frame than P1 at the cost
    // of ~2x encode time. On L40S-6Q at 1080p60, P4 encode time is ~0.8ms
    // vs P1 at ~0.4ms — both well within the 16.67ms frame budget.
    //
    // Per AMD Streaming SDK: AMF_VIDEO_ENCODER_QUALITY_PRESET = BALANCED
    // (equivalent to NVENC P4). AMD's QoS never adjusts the preset at runtime.
    //
    // Per NVIDIA NVENC PG §8.4: NvEncReconfigureEncoder can change bitrate,
    // framerate, and resolution on-the-fly, but NOT preset or tuning info.
    // The preset is locked at NvEncInitializeEncoder time.
    //
    // SFE implicit mode works with P1-P4 at LL/ULL — P4 is valid.
    encConfig.preset            = video::EncoderPreset::P4;
    encConfig.tuning            = video::EncoderTuning::ULTRA_LOW_LATENCY;
    encConfig.rateControl       = video::RateControlMode::CBR;
    encConfig.averageBitRate    = static_cast<uint32_t>(m_config.videoBitrate);
    // Per NVIDIA SDK AppEncLowLatency.cpp line 83: maxBitRate = averageBitRate
    encConfig.maxBitRate        = static_cast<uint32_t>(m_config.videoBitrate);
    // Per NVIDIA Video Codec SDK 13.0 Programming Guide §9: a very low VBV
    // buffer size (single frame = bitrate/framerate) is the low-latency
    // game-streaming setting, because that immediacy is what bounds latency to
    // a single frame. Enlarging it trades quality smoothing for bitrate
    // overshoot and packet loss on a constrained path.
    // 0 = auto-calculate that single frame in VideoEncodeEngine::Init().
    encConfig.vbvBufferSize     = 0;
    // Per NVIDIA SDK AppEncLowLatency.cpp line 68: gopLength = NVENC_INFINITE_GOPLENGTH
    // Periodic IDR causes bitrate spikes that break 3-5 Mbps connections.
    // Error recovery uses WebRTC PLI/FIR → forceIDR instead.
    encConfig.gopLength         = 0xFFFFFFFF;  // NVENC_INFINITE_GOPLENGTH
    encConfig.bFrames           = 0;
    encConfig.enableSpatialAQ   = true;
    encConfig.enableTemporalAQ  = false;  // Disabled: uses extra CUDA VRAM on vGPU
    encConfig.enableLTR         = true;
    encConfig.maxLTRFrames      = 2;
    encConfig.inputFormat       = video::PixelFormat::NV12;
    encConfig.enableOutputInVidmem = false;  // Keep bitstream in system memory to save vGPU VRAM
    encConfig.enableAsyncMode   = false;

    // Store encoder config — NVENC init is DEFERRED to the capture thread.
    //
    // NVIDIA threading model: all NVENC API calls (NvEncOpenEncodeSessionEx,
    // NvEncInitializeEncoder, NvEncEncodePicture, NvEncLockBitstream, etc.)
    // must happen on the SAME thread with the CUDA context current.
    //
    // AMD's AMF encoder is COM-based and thread-safe, so AMD inits here on
    // the main thread. We cannot — Init() just stores the config, and the
    // actual NVENC session is opened on the first SubmitCapturedFrame() call
    // from the capture thread in AVStreamer::VideoCaptureThreadFunc().
    //
    // See: NvFBCToGLEnc.c reference — capture + encode + lock all in one loop.
    if (!m_videoOutput->Init(encConfig))
    {
        std::cerr << "[NimbusStreamServer] MonoscopicVideoOutput::Init (config store) failed\n";
        m_videoOutput.reset();
        return false;
    }

    // NVIDIA keyframe recovery: gopLength=INFINITE means no periodic IDR.
    // Per NVIDIA SDK AppEncLowLatency.cpp: infinite GOP for streaming.
    // Error recovery per NVIDIA NVENC PG v13.0 §8.13:
    //   1. Intra Refresh (automatic) — configured in NvencH264Encoder::ConfigureCodecParams
    //      enableIntraRefresh=1, intraRefreshPeriod=60, intraRefreshCnt=5
    //   2. Reference Picture Invalidation — NvEncInvalidateRefFrames via DataChannel
    //   3. LTR frames — enableLTR=1, ltrNumFrames=2
    //
    // ForceIDR is ONLY for session boundaries (not error recovery):
    //   - OnReadyToReceiveVideo → ForceKeyFrame (new client joins)
    //   - OnForceUpdateRequest → ForceKeyFrame (server-initiated)
    //   - Resolution change → NvEncReconfigureEncoder with forceIDR=1
    //
    // PLI/FIR from WebRTC is IGNORED (NVIDIA hardware doesn't use it).

    // AMD pattern: init audio output pipeline (encoder + transport)
    // ALSA captures S16LE interleaved; WebRTC's Opus encoder handles encoding
    if (m_audioOutput && m_alsaCapture)
    {
        // Init AudioOutput first (encoder + transport adapter)
        NAudioFormat captureFormat = NAudioFormat::S16;
        int32_t captureSampleRate = static_cast<int32_t>(m_audioCaptureRate);
        int32_t captureChannels = static_cast<int32_t>(m_audioCaptureCh);
        int32_t captureLayout = AudioChannelLayout::LAYOUT_STEREO;

        auto audioResult = m_audioOutput->Init(
            captureFormat, captureSampleRate, captureChannels, captureLayout,
            m_audioStreamDescriptor.GetSamplingRate(),
            m_audioStreamDescriptor.GetNumOfChannels(),
            m_audioStreamDescriptor.GetLayout(),
            m_audioStreamDescriptor.GetBitrate());

        if (audioResult != audio::Result::OK)
        {
            std::cerr << "[NimbusStreamServer] AudioOutput::Init failed (non-fatal)\n";
            m_audioOutput.reset();
        }
        else
        {
            // Deferred ALSADirectCapture::Init — AudioOutput exists now.
            // ALSADirectCapture::Init(sampleRate, channels, format, callback, device)
            // starts the capture thread automatically. The callback feeds
            // captured PCM into AudioOutput::SubmitInput.
            auto audioOut = m_audioOutput;
            bool captureOk = m_alsaCapture->Init(
                m_audioCaptureRate, m_audioCaptureCh, captureFormat,
                [audioOut](const uint8_t* data, size_t size, int64_t pts, int64_t duration) {
                    if (audioOut) {
                        audioOut->SubmitInput(data, size, pts, duration);
                    }
                },
                "default");  // PipeWire ALSA plugin or snd-dummy — "default" works with both

            if (!captureOk)
            {
                std::cerr << "[NimbusStreamServer] ALSA capture init failed (non-fatal)\n";
                m_alsaCapture.reset();
            }
            else
            {
                std::cerr << "[NimbusStreamServer] Audio pipeline: ALSA → Opus → transport (zero middlemen)\n";

                // Feed raw PCM directly to WebRTC audio tracks.
                // WebRTC's built-in Opus encoder handles encoding, DTX, FEC,
                // bandwidth adaptation. No external Opus encoder needed for WebRTC.
                // PCM → OpusPassThroughSource → WebRTC Opus → RTP → browser.
                auto webrtcTransport = std::static_pointer_cast<transport_webrtc::WebRTCServerTransportImpl>(m_transport);
                if (webrtcTransport)
                {
                    const auto sampleRate = m_audioCaptureRate;
                    const auto channels   = m_audioCaptureCh;
                    m_alsaCapture->SetSecondaryCallback(
                        [webrtcTransport, sampleRate, channels](
                            const uint8_t* data, size_t size, int64_t pts, int64_t duration) {
                            // ALSADirectCapture delivers S16LE interleaved PCM
                            // and PushRawAudioToSessions expects the TOTAL
                            // number of int16 values, not frames-per-channel.
                            const int16_t* pcmData = reinterpret_cast<const int16_t*>(data);
                            const size_t interleavedSampleCount = size / sizeof(int16_t);
                            if (interleavedSampleCount == 0 || channels == 0) return;
                            webrtcTransport->PushRawAudioToSessions(
                                pcmData, interleavedSampleCount, sampleRate, channels);
                            (void)pts;
                            (void)duration;
                        });
                    std::cerr << "[NimbusStreamServer] Audio: ALSA S16 PCM → WebRTC Opus → RTP (direct)\n";
                }
            }
        }
    }

    // AMD pattern: init QoS
    if (m_qos)
    {
        util::QoS::InitParams qosParams;
        qosParams.strategy = util::QoS::QoSStrategy::ADJUST_NONE;
        if (enableQoSBitrate && enableQoSFramerate)
            qosParams.strategy = util::QoS::QoSStrategy::ADJUST_BOTH;
        else if (enableQoSFramerate)
            qosParams.strategy = util::QoS::QoSStrategy::ADJUST_FRAMERATE;
        else if (enableQoSBitrate)
            qosParams.strategy = util::QoS::QoSStrategy::ADJUST_VIDEOBITRATE;

        qosParams.maxFramerate = static_cast<float>(m_config.fps);
        qosParams.minFramerate = static_cast<float>(m_config.qosMinFramerate);
        qosParams.maxBitrate = m_config.videoBitrate;
        qosParams.minBitrate = m_config.qosMinBitrate;
        qosParams.bitrateStep = m_config.videoBitrate / 10;
        qosParams.controlsBitrate = m_config.transport != "webrtc";

        m_qos->Init(qosParams);
    }

    // ── Latency Budget Controller ────────────────────────────────────────
    // Technique 1: Adaptive capture rate from budget allocation.
    // Technique 3: PID controller for client decode buffer.
    // Technique 5: Jitter predictor for VBV sizing.
    //
    // Budget: 50ms total input-to-photon target for cloud gaming.
    // Allocations tuned for typical 1080p60 over 20-40ms RTT links.
    {
        util::LatencyBudgetController::BudgetAllocation budget;
        budget.totalBudgetUs  = 50000;  // 50ms total latency target
        budget.captureAllocUs = 2000;   // 2ms NvFBC grab
        budget.encodeAllocUs  = 5000;   // 5ms NVENC P4 encode
        budget.networkAllocUs = 25000;  // 25ms one-way network
        budget.decodeAllocUs  = 5000;   // 5ms client decode
        budget.displayAllocUs = 8000;   // 8ms client vsync/present
        budget.reserveUs      = 5000;   // 5ms safety margin

        m_latencyController = std::make_shared<util::LatencyBudgetController>();
        m_latencyController->Init(
            budget,
            m_config.videoBitrate,
            static_cast<float>(m_config.fps),
            static_cast<uint32_t>(m_config.resolutionW),
            static_cast<uint32_t>(m_config.resolutionH));

        // Wire reconfigure callback — when the controller decides to change
        // VBV or force keyframe, apply it to the encoder.
        auto videoOut = m_videoOutput.get();
        m_latencyController->SetReconfigureCallback(
            [videoOut](const util::LatencyBudgetController::ControlOutput& output) {
                if (!videoOut) return;
                if (output.forceKeyframe)
                {
                    videoOut->ForceKeyFrame();
                }
                // VBV and slice dispatch changes would go through
                // VideoEncodeEngine::Reconfigure() — future integration.
            });

        m_avStreamer->SetLatencyController(m_latencyController);
        std::cerr << "[NimbusStreamServer] LatencyBudgetController: budget=50ms, "
                  << m_config.fps << "fps, " << (m_config.videoBitrate / 1000000) << "Mbps\n";
    }

    // Wire RTT measurement from WebRTC DataChannel ping/pong
    {
        auto webrtcTransport = std::static_pointer_cast<transport_webrtc::WebRTCServerTransportImpl>(m_transport);
        if (webrtcTransport && m_latencyController)
        {
            std::shared_ptr<util::LatencyBudgetController> lc = m_latencyController;
            webrtcTransport->SetRttCallback(
                [lc](int64_t rttUs) {
                    lc->OnRttMeasurement(rttUs);
                });
        }
    }

    // AMD pattern: init AVStreamer with all pipeline components
    bool result = m_avStreamer->Init(
        m_nvfbcCapture.get(),
        m_videoOutput.get(),
        m_videoTransmitterAdapter,
        m_audioOutput,
        m_audioTransmitterAdapter,
        m_qos,
        m_cudaContext);

    if (result)
    {
        m_avStreamerInitialized = true;
        std::cerr << "[NimbusStreamServer] AVStreamer initialized — pipeline ready\n";
    }

    return result;
}

// ── InitControllers (AMD: MouseControllerLnx + KeyboardControllerLnx + GameControllerLnx) ──

bool ServerAppLinux::InitControllers()
{
    if (!ServerApp::InitControllers()) return false;
    if (!m_controllerManager) return false;

    auto mgr = m_controllerManager;
    m_mouseInjector = std::make_shared<ctls::svr::UinputMouseInjector>(mgr);
    mgr->AddController(m_mouseInjector);
    m_keyboardInjector = std::make_shared<ctls::svr::UinputKeyboardInjector>(mgr);
    mgr->AddController(m_keyboardInjector);

    m_gamepadInjector = std::make_shared<ctls::svr::UinputGamepadInjector>(mgr, 0);
    mgr->AddController(m_gamepadInjector);
#ifdef NSDK_USE_INPUTTINO
    std::cerr << "[NimbusStreamServer] Controllers: uinput mouse + keyboard, "
              << "leased DualSense (inputtino UHID) / Xbox / DS4 fallback\n";
#else
    std::cerr << "[NimbusStreamServer] Controllers: uinput mouse + keyboard + leased gamepad\n";
#endif
    return true;
}

    return true;
}

// ── InitAudioCapture (AMD: AMFAudioCapture → PulseAudio loopback) ────────────

bool ServerAppLinux::InitAudioCapture()
{
    if (!ServerApp::InitAudioCapture()) return false;

    // AMD pattern: create capture object here, but defer Init() to InitStreamer()
    // where AudioOutput exists. AMD's WASAPI capture has the same two-phase pattern:
    // create component in InitAudioCapture, wire to pipeline in InitStreamer.
    //
    // ALSA direct capture — no PulseAudio/PipeWire daemon needed.
    // Reads PCM directly from kernel snd-dummy via ALSA snd_pcm_readi().
    m_alsaCapture = std::make_shared<audio::ALSADirectCapture>();

    // Store config for deferred init (ALSADirectCapture::Init needs AudioOutput
    // which is created later in InitStreamer)
    m_audioCaptureRate = static_cast<uint32_t>(m_config.audioSampleRate);
    m_audioCaptureCh = static_cast<uint32_t>(m_config.audioChannels);

    // Update audio stream descriptor with capture parameters
    m_audioStreamDescriptor.SetSamplingRate(static_cast<int32_t>(m_audioCaptureRate));
    m_audioStreamDescriptor.SetNumOfChannels(static_cast<int32_t>(m_audioCaptureCh));
    m_audioStreamDescriptor.SetLayout(AudioChannelLayout::LAYOUT_STEREO);

    std::cerr << "[NimbusStreamServer] ALSA direct capture created: "
              << m_audioCaptureRate << " Hz, " << m_audioCaptureCh << " ch (no PulseAudio needed)\n";
    return true;
}

void ServerAppLinux::TerminateAudioCapture()
{
    if (m_alsaCapture)
    {
        m_alsaCapture->Terminate();
        m_alsaCapture.reset();
    }
}

// ── InitAudioCodec (AMD: AudioEncoderOPUS → OpusEncoder) ─────────────────────

bool ServerAppLinux::InitAudioCodec()
{
    if (!ServerApp::InitAudioCodec()) return false;

    // AMD pattern: create concrete encoder based on codec string
    std::string codec = m_config.audioCodec;
    std::transform(codec.begin(), codec.end(), codec.begin(),
        [](unsigned char c) { return std::tolower(c); });

    if (codec == "opus")
    {
        m_audioEncoder = std::make_shared<audio::OpusEncoder>();
    }
    else
    {
        std::cerr << "[NimbusStreamServer] Unsupported audio codec: " << codec
                  << " (only opus supported on Linux)\n";
        return false;
    }

    // Update audio stream descriptor with codec info
    m_audioStreamDescriptor.SetCodec(m_audioEncoder->GetCodecName());
    m_audioStreamDescriptor.SetBitrate(static_cast<int32_t>(m_config.audioBitrate));

    std::cerr << "[NimbusStreamServer] Audio encoder: " << m_audioEncoder->GetCodecName()
              << " @ " << (m_config.audioBitrate / 1000) << " kbps\n";
    return true;
}

// ── RunServer ────────────────────────────────────────────────────────────────

bool ServerAppLinux::RunServer()
{
    std::cerr << "[NimbusStreamServer] Running on port " << m_port << ". Ctrl+C to stop.\n";
    while (!s_signalReceived.load())
    {
        PollSeatState();
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    std::cerr << "[NimbusStreamServer] Shutdown signal received\n";
    return true;
}

} // namespace nsdk

#endif

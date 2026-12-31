// SPDX-License-Identifier: GPL-3.0-only
// Parts of this file come from Sunshine (https://github.com/LizardByte/Sunshine),
// Copyright (c) LizardByte and the Sunshine contributors, GPL-3.0-only.
// Changed for the Nimbuz streaming engine by NimbusPlay, 2025-2026.
// This notice goes before any other licence note in this file.

// MIT License
//
// Copyright (c) 2025 NimbusPlay. All rights reserved.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.
//
// ServerAppWin — Windows platform: DXGI + CUDA + NvFBC + NVENC + WASAPI + SendInput/ViGEm
//
// AMD ref: samples/RemoteDesktopServer/RemoteDesktopServerWin.cpp
// AMD pattern (followed 1:1):
//   - OnAppInit:        InitDX (DX11/DX12 device + AMFContext) → DXGI adapter + CUDA context
//   - InitVideoCapture: AMFDisplayCapture / Desktop Duplication → NvFBC session
//   - InitVideoCodec:   GPUEncoderH264/HEVC/AV1 → NvencH264/HEVC/AV1Encoder
//   - InitStreamer:     create adapters, output, QoS, init AVStreamer (AMD 1:1, mirrors Linux)
//   - InitControllers:  MouseControllerWin + KeyboardControllerWin + 4x GameControllerWin
//                       + TouchScreenControllerWin → Win*Injector equivalents
//   - NO capture thread here — that lives in AVStreamer (AMD pattern)

#ifdef _WIN32

#include "ServerAppWin.h"

#include "sdk/video/NvFBCCapture.h"
#include "sdk/video/win/VirtualDisplayConfig.h"
#include "sdk/video/encoders/NvencH264Encoder.h"
#include "sdk/video/encoders/NvencHEVCEncoder.h"
#include "sdk/video/encoders/NvencAV1Encoder.h"
#include "sdk/audio/win/WASAPILoopbackCapture.h"
#include "sdk/audio/win/VirtualAudioSink.h"
#include "sdk/audio/encoders/OpusEncoder.h"
#include "sdk/controllers/server/win/WinMouseInjector.h"
#include "sdk/controllers/server/win/WinKeyboardInjector.h"
#include "sdk/controllers/server/win/WinGamepadInjector.h"
#include "sdk/controllers/server/win/WinTouchInjector.h"
#include "sdk/transports/transport-webrtc/WebRTCServerTransportImpl.h"
#include "sdk/util/latency/LatencyBudgetController.h"

#include <tlhelp32.h>

#include <iostream>
#include <algorithm>
#include <thread>
#include <chrono>
#include <cctype>
#include <cstdlib>
#include <cstring>

#pragma comment(lib, "dxgi.lib")

namespace nsdk
{

using namespace transport_common;

// AMD ref: GAME_USER_MAX_COUNT = 4 (RemoteDesktopServerWin.cpp)
static constexpr int8_t GAME_USER_MAX_COUNT = 4;

std::atomic<bool> ServerAppWin::s_ctrlReceived{false};

// ── Console control handler (AMD: RedirectIOToConsole + interactive loop) ─────

BOOL WINAPI ServerAppWin::ConsoleCtrlHandler(DWORD ctrlType)
{
    switch (ctrlType)
    {
    case CTRL_C_EVENT:
    case CTRL_BREAK_EVENT:
    case CTRL_CLOSE_EVENT:
    case CTRL_SHUTDOWN_EVENT:
        std::cerr << "[NimbusStreamServer] Console control event received: " << ctrlType << "\n";
        s_ctrlReceived.store(true);
        return TRUE;
    default:
        return FALSE;
    }
}

ServerAppWin::ServerAppWin() {}

ServerAppWin::~ServerAppWin()
{
    Terminate();
}

// ── OnAppInit (AMD: InitDX → DX11/DX12 device + AMFContext) ──────────────────

bool ServerAppWin::OnAppInit()
{
    if (!ServerApp::OnAppInit()) return false;

    // Install console control handler for graceful shutdown (AMD: interactive console)
    if (SetConsoleCtrlHandler(ConsoleCtrlHandler, TRUE) == FALSE)
    {
        std::cerr << "[NimbusStreamServer] Warning: failed to install console control handler\n";
    }

    // AMD InitDX selects a DX11/DX12 device and creates AMFContext from it.
    // NVIDIA equivalent: enumerate DXGI adapters → pick NVIDIA GPU → create a
    // floating CUDA context bound to that physical device (matched by LUID).
    if (!InitDXGI()) return false;
    if (!InitCUDA()) return false;

    return true;
}

void ServerAppWin::OnAppTerminate()
{
    video::VirtualDisplayConfig::StopModeLock();
    TerminateAudioCapture();
    TerminateVideoCapture();
    TerminateCUDA();
    TerminateDXGI();
    SetConsoleCtrlHandler(ConsoleCtrlHandler, FALSE);
    ServerApp::OnAppTerminate();
}

// ── InitDXGI (AMD: DeviceDX11/DeviceDX12.Init — select the GPU) ──────────────

bool ServerAppWin::InitDXGI()
{
    // Enumerate DXGI adapters to find the NVIDIA GPU and capture its LUID.
    // Per Microsoft DXGI docs: IDXGIFactory1::EnumAdapters1 + GetDesc1.
    // NVIDIA PCI vendor ID = 0x10DE.
    HRESULT hr = CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&m_dxgiFactory));
    if (FAILED(hr) || m_dxgiFactory == nullptr)
    {
        std::cerr << "[NimbusStreamServer] Failed to create DXGI factory, hr=0x"
                  << std::hex << hr << std::dec << "\n";
        return false;
    }

    IDXGIAdapter1* adapter = nullptr;
    bool foundNvidia = false;
    for (UINT i = 0; m_dxgiFactory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i)
    {
        DXGI_ADAPTER_DESC1 desc = {};
        adapter->GetDesc1(&desc);

        if (desc.VendorId == 0x10DE)  // NVIDIA
        {
            m_dxgiAdapter = adapter;
            m_nvidiaLuid  = desc.AdapterLuid;   // Used to match the CUDA device
            m_haveLuid    = true;
            foundNvidia   = true;

            char adapterName[256] = {};
            WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, adapterName, sizeof(adapterName), nullptr, nullptr);
            std::cerr << "[NimbusStreamServer] DXGI: selected NVIDIA adapter: " << adapterName
                      << " (VRAM: " << (desc.DedicatedVideoMemory / (1024 * 1024)) << " MB)\n";
            break;
        }
        else
        {
            adapter->Release();
        }
    }

    if (!foundNvidia)
    {
        std::cerr << "[NimbusStreamServer] No NVIDIA GPU found via DXGI enumeration\n";
        return false;
    }
    return true;
}

void ServerAppWin::TerminateDXGI()
{
    if (m_dxgiAdapter != nullptr)
    {
        m_dxgiAdapter->Release();
        m_dxgiAdapter = nullptr;
    }
    if (m_dxgiFactory != nullptr)
    {
        m_dxgiFactory->Release();
        m_dxgiFactory = nullptr;
    }
}

// ── InitCUDA (AMD: AMFContext::InitDX11/InitDX12 from the selected device) ───
//
// NVIDIA threading/zero-copy model (nvidia-sdk-reference.md): NVENC and NvFBC
// share a single floating CUDA context. We match the DXGI-selected NVIDIA GPU
// to its CUDA device via cuDeviceGetLuid (CUDA Driver API, Windows-only) so the
// CUDA context lives on the SAME physical GPU the desktop is rendered on — this
// is what makes the NvFBC→NVENC path a true on-GPU zero-copy.
//
// cuDeviceGetLuid signature (verified, CUDA Driver API Device Management):
//   CUresult cuDeviceGetLuid(char* luid, unsigned int* deviceNodeMask, CUdevice dev)
// LUID is 8 bytes, identical layout to Windows LUID / DXGI AdapterLuid.

bool ServerAppWin::InitCUDA()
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

    // Match the CUDA device to the DXGI adapter by LUID.
    CUdevice device = 0;
    bool deviceSelected = false;
    if (m_haveLuid)
    {
        for (int i = 0; i < deviceCount; ++i)
        {
            CUdevice cand = 0;
            if (cuDeviceGet(&cand, i) != CUDA_SUCCESS) continue;

            char luid[8] = {};
            unsigned int nodeMask = 0;
            if (cuDeviceGetLuid(luid, &nodeMask, cand) != CUDA_SUCCESS) continue;

            if (std::memcmp(luid, &m_nvidiaLuid, sizeof(LUID)) == 0)
            {
                device = cand;
                m_cudaDevice = i;
                deviceSelected = true;
                break;
            }
        }
    }

    if (!deviceSelected)
    {
        // Fallback: first CUDA device (single-GPU VM — the common cloud case)
        if (cuDeviceGet(&device, 0) != CUDA_SUCCESS)
        {
            std::cerr << "[NimbusStreamServer] cuDeviceGet failed\n";
            return false;
        }
        m_cudaDevice = 0;
        std::cerr << "[NimbusStreamServer] CUDA device LUID match not found — using device 0\n";
    }

    char name[256] = {};
    cuDeviceGetName(name, sizeof(name), device);
    size_t mem = 0; cuDeviceTotalMem(&mem, device);
    int major = 0, minor = 0;
    cuDeviceGetAttribute(&major, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR, device);
    cuDeviceGetAttribute(&minor, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR, device);
    std::cerr << "[NimbusStreamServer] GPU " << m_cudaDevice << ": " << name
              << " (SM " << major << "." << minor << ", " << (mem / (1024 * 1024)) << " MB)\n";

    // cuCtxCreate's prototype changed in CUDA 13.0: the `cuCtxCreate` macro now
    // maps to cuCtxCreate_v4(CUcontext*, CUctxCreateParams*, unsigned int flags,
    // CUdevice) — a new 2nd param for execution-affinity / green contexts. On
    // CUDA <= 12.x it is the classic 3-arg cuCtxCreate(CUcontext*, flags,
    // CUdevice). The build VM has both 12.6 and 13.0, and CMake may select
    // either, so branch on CUDA_VERSION (defined in cuda.h) and pass nullptr for
    // the new params (= default floating context, same behavior as the 3-arg form).
#if defined(CUDA_VERSION) && CUDA_VERSION >= 13000
    res = cuCtxCreate(&m_cudaContext, nullptr, CU_CTX_SCHED_BLOCKING_SYNC, device);
#else
    res = cuCtxCreate(&m_cudaContext, CU_CTX_SCHED_BLOCKING_SYNC, device);
#endif
    if (res != CUDA_SUCCESS)
    {
        const char* err = nullptr; cuGetErrorString(res, &err);
        std::cerr << "[NimbusStreamServer] cuCtxCreate failed: " << (err ? err : "?") << "\n";
        return false;
    }

    CUcontext dummy; cuCtxPopCurrent(&dummy);  // Float the context (NVENC requirement)
    std::cerr << "[NimbusStreamServer] CUDA context created (floating)\n";
    return true;
}

void ServerAppWin::TerminateCUDA()
{
    if (m_cudaContext) { cuCtxDestroy(m_cudaContext); m_cudaContext = nullptr; }
}

// ── InitVideoCapture (AMD: AMFDisplayCapture / Desktop Duplication) ──────────
//
// Windows desktop capture uses the SAME NvFBCCapture component as Linux, but
// its Windows backend (NvFBCCaptureWin.cpp) is the DXGI Desktop Duplication
// pipeline — a 1:1 port of Sunshine's Windows capture path (duplication_t in
// .sunshine-ref/src/platform/windows/display_base.cpp). NVIDIA deprecated NvFBC
// on Windows 10+ (developer.nvidia.com/capture-sdk); Sunshine — the proven
// low-latency reference — uses IDXGIOutputDuplication, NOT Windows.Graphics.Capture.
// IDXGIOutput5::DuplicateOutput1 duplicates the NVIDIA VGX output; AcquireNextFrame
// returns DXGI_ERROR_WAIT_TIMEOUT on a static desktop (so the loop never stalls)
// and we re-emit the last frame for steady FPS. The captured BGRA frame is
// CUDA-mapped and then NVENC-encoded.
// Two-phase init mirrors Linux exactly: LoadAndCheckStatus on the main thread,
// then InitOnCaptureThread from the AVStreamer capture thread.

video::ModeLimits ServerAppWin::StreamModeLimits() const
{
    video::ModeLimits limits;
    limits.ceilingWidth = static_cast<uint32_t>(m_config.maxResolutionW);
    limits.ceilingHeight = static_cast<uint32_t>(m_config.maxResolutionH);
    // The launch size is the operator's choice and always allowed.
    if (static_cast<int64_t>(m_config.resolutionW) * m_config.resolutionH >
        static_cast<int64_t>(m_config.maxResolutionW) * m_config.maxResolutionH)
    {
        limits.ceilingWidth = static_cast<uint32_t>(m_config.resolutionW);
        limits.ceilingHeight = static_cast<uint32_t>(m_config.resolutionH);
    }
    limits.encoderMax = m_config.videoCodec == "h264" ? video::kH264MaxSide : video::kHevcMaxSide;
    return limits;
}

bool ServerAppWin::InitVideoCapture()
{
    if (!ServerApp::InitVideoCapture()) return false;
    if (!m_cudaContext) return false;

    // ── Virtual display prep (Sunshine 1:1) ──────────────────────────────────
    // Make the Virtual Display Driver the PRIMARY display at the stream resolution
    // BEFORE creating the duplication, so DXGI Desktop Duplication targets the VDD
    // output (a real composited head) instead of the 1024x768 Basic Display
    // fallback. Runs in THIS process, which is the interactive session (DXGI-DD
    // requirement), so no scheduled task and no cross-session launch is needed.
    // Best-effort: a failure here never aborts capture (the VDD may already be
    // primary, or absent on a dev box).
    if (video::VirtualDisplayConfig::SetVirtualDisplayPrimary(
            static_cast<uint32_t>(m_config.resolutionW),
            static_cast<uint32_t>(m_config.resolutionH),
            static_cast<uint32_t>(m_config.fps)))
    {
        std::cerr << "[NimbusStreamServer] Virtual Display set primary at "
                  << m_config.resolutionW << "x" << m_config.resolutionH
                  << " @ " << m_config.fps << " Hz (DXGI-DD capture target)\n";
    }
    else
    {
        std::cerr << "[NimbusStreamServer] Virtual Display not set primary (VDD absent or "
                  << "already primary) — continuing with current desktop topology\n";
    }

    // Start in SDR. A session whose player has an HDR screen turns HDR on
    // (AVStreamer::ApplyPendingDynamicRange).
    video::VirtualDisplayConfig::SetVirtualDisplayHdr(false);

    // A launch size the display does not offer would leave capture and desktop at
    // different sizes; use the closest one it does.
    if (const auto mode = video::PickDisplayMode(video::VirtualDisplayConfig::ListVirtualDisplayModes(),
                                                 static_cast<uint32_t>(m_config.resolutionW),
                                                 static_cast<uint32_t>(m_config.resolutionH), StreamModeLimits());
        mode && (static_cast<int32_t>(mode->width) != m_config.resolutionW ||
                 static_cast<int32_t>(mode->height) != m_config.resolutionH))
    {
        std::cerr << "[NimbusStreamServer] " << m_config.resolutionW << "x" << m_config.resolutionH
                  << " is not available; starting at " << mode->width << "x" << mode->height << "\n";
        m_config.resolutionW = static_cast<int32_t>(mode->width);
        m_config.resolutionH = static_cast<int32_t>(mode->height);
    }

    // SetVirtualDisplayPrimary arranges topology only. Set size and refresh in one
    // modeset so DWM composes (and games present) as fast as we capture: a later
    // size-only modeset in the capture init would let Windows pick the refresh.
    uint32_t displayHz = 0;
    if (!video::VirtualDisplayConfig::SetVirtualDisplayMode(
            static_cast<uint32_t>(m_config.resolutionW),
            static_cast<uint32_t>(m_config.resolutionH),
            static_cast<uint32_t>(m_config.fps), displayHz))
    {
        displayHz = video::VirtualDisplayConfig::SetVirtualDisplayRefresh(
            static_cast<uint32_t>(m_config.fps));
    }
    if (displayHz != 0)
    {
        std::cerr << "[NimbusStreamServer] Virtual Display refresh " << displayHz
                  << " Hz for " << m_config.fps << " fps\n";
    }

    // Games follow the stream's resolution and refresh, whatever their own menu
    // says. NIMBUS_DISPLAY_LOCK=0 turns this off.
    const char* lockEnv = std::getenv("NIMBUS_DISPLAY_LOCK");
    if (!lockEnv || lockEnv[0] != '0') video::VirtualDisplayConfig::StartModeLock();

    // The CUDA context must be current on the calling thread for the CUDA-D3D11
    // interop registration. Push it, set up capture, then pop to floating.
    CUresult cuRes = cuCtxPushCurrent(m_cudaContext);
    if (cuRes != CUDA_SUCCESS)
    {
        std::cerr << "[NimbusStreamServer] cuCtxPushCurrent failed: " << cuRes << "\n";
        return false;
    }

    m_nvfbcCapture = std::make_unique<video::NvFBCCapture>(m_cudaContext);

    // Phase 1 (main thread): create the D3D11 device on the NVIDIA adapter and
    // resolve the output/resolution. DuplicateOutput + CUDA registration are
    // deferred to InitOnCaptureThread on the AVStreamer capture thread.
    if (!m_nvfbcCapture->LoadAndCheckStatus(
            static_cast<uint32_t>(m_config.resolutionW),
            static_cast<uint32_t>(m_config.resolutionH),
            static_cast<uint32_t>(m_config.fps)))
    {
        std::cerr << "[NimbusStreamServer] DXGI Desktop Duplication capture init failed\n";
        m_nvfbcCapture.reset();
        CUcontext dummy; cuCtxPopCurrent(&dummy);
        return false;
    }

    CUcontext dummy; cuCtxPopCurrent(&dummy);  // Back to floating

    std::cerr << "[NimbusStreamServer] DXGI Desktop Duplication capture: "
              << m_nvfbcCapture->GetWidth() << "x" << m_nvfbcCapture->GetHeight()
              << " @ " << m_config.fps << " fps (DXGI-DD -> CUDA -> NVENC on NVIDIA VGX)\n";
    return true;
}

void ServerAppWin::TerminateVideoCapture()
{
    if (m_nvfbcCapture) { m_nvfbcCapture->Terminate(); m_nvfbcCapture.reset(); }
}

// ── InitVideoCodec (AMD: GPUEncoderH264/HEVC/AV1 → NvencH264/HEVC/AV1) ───────
//   Identical codec-selection logic to ServerAppLinux::InitVideoCodec.

bool ServerAppWin::InitVideoCodec()
{
    if (!ServerApp::InitVideoCodec()) return false;
    if (!m_cudaContext) return false;

    std::string codec = m_config.videoCodec;
    std::transform(codec.begin(), codec.end(), codec.begin(), [](unsigned char c) { return std::tolower(c); });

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

void ServerAppWin::TerminateVideoCodec()
{
    ServerApp::TerminateVideoCodec();
}

// ── InitAudioCapture (AMD: AMFAudioCapture → WASAPI loopback on Windows) ──────
//
// AMD pattern: create the capture object here, defer Init() to InitStreamer()
// where AudioOutput exists. This mirrors ServerAppLinux::InitAudioCapture which
// creates ALSADirectCapture here and wires it in InitStreamer.
bool ServerAppWin::InitAudioCapture()
{
    if (!ServerApp::InitAudioCapture()) return false;

    // ── Virtual audio sink prep (Sunshine 1:1) ───────────────────────────────
    // A cloud host has no physical speakers, so WASAPI loopback would capture
    // silence unless a render endpoint is the default device. Select the virtual
    // sink ("Steam Streaming Speakers", production-signed, loads under Secure Boot)
    // and set it as the default render endpoint for all roles via IPolicyConfig —
    // exactly as Sunshine does — so the game renders into it and our loopback
    // captures the mix. Best-effort: capture still starts if this fails.
    if (audio::VirtualAudioSink::SelectDefaultVirtualSink())
    {
        std::cerr << "[NimbusStreamServer] Virtual audio sink selected as default render endpoint: '"
                  << audio::VirtualAudioSink::CurrentDefaultRenderName() << "'\n";
    }
    else
    {
        std::cerr << "[NimbusStreamServer] Virtual audio sink not selected (Steam Streaming "
                  << "Speakers absent?) — loopback will use current default: '"
                  << audio::VirtualAudioSink::CurrentDefaultRenderName() << "'\n";
    }

    // WASAPI loopback capture — Windows-native system-audio loopback on the
    // default render endpoint (per Microsoft Core Audio docs). Drop-in
    // replacement for ALSADirectCapture: same callback interface.
    m_wasapiCapture = std::make_shared<audio::WASAPILoopbackCapture>();

    // Store config for deferred Init() (AudioOutput is created in InitStreamer).
    m_audioCaptureRate = static_cast<uint32_t>(m_config.audioSampleRate);
    m_audioCaptureCh   = static_cast<uint32_t>(m_config.audioChannels);

    // Update audio stream descriptor with capture parameters (matches Linux)
    m_audioStreamDescriptor.SetSamplingRate(static_cast<int32_t>(m_audioCaptureRate));
    m_audioStreamDescriptor.SetNumOfChannels(static_cast<int32_t>(m_audioCaptureCh));
    m_audioStreamDescriptor.SetLayout(AudioChannelLayout::LAYOUT_STEREO);

    std::cerr << "[NimbusStreamServer] WASAPI loopback capture created: "
              << m_audioCaptureRate << " Hz, " << m_audioCaptureCh
              << " ch (deferred init in InitStreamer)\n";
    return true;
}

void ServerAppWin::TerminateAudioCapture()
{
    if (m_wasapiCapture)
    {
        m_wasapiCapture->Terminate();
        m_wasapiCapture.reset();
    }
    ServerApp::TerminateAudioCapture();
}

// ── InitAudioCodec (AMD: AudioEncoderOPUS → OpusEncoder) — 1:1 with Linux ────

bool ServerAppWin::InitAudioCodec()
{
    if (!ServerApp::InitAudioCodec()) return false;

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
                  << " (only opus supported)\n";
        return false;
    }

    m_audioStreamDescriptor.SetCodec(m_audioEncoder->GetCodecName());
    m_audioStreamDescriptor.SetBitrate(static_cast<int32_t>(m_config.audioBitrate));

    std::cerr << "[NimbusStreamServer] Audio encoder: " << m_audioEncoder->GetCodecName()
              << " @ " << (m_config.audioBitrate / 1000) << " kbps\n";
    return true;
}

// ── InitStreamer (AMD 1:1: create adapters, output, QoS, init AVStreamer) ────
//   Byte-for-byte the same pipeline wiring as ServerAppLinux::InitStreamer,
//   with WASAPILoopbackCapture substituted for ALSADirectCapture.

bool ServerAppWin::InitStreamer()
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

    // AMD pattern: video transmitter adapter with QoS (3-arg constructor)
    m_videoTransmitterAdapter = std::make_shared<video::VideoTransmitterAdapter>(
        m_transport, DEFAULT_STREAM, m_qos);

    // AMD pattern: MonoscopicVideoOutput with adapter + encoder + capture
    m_videoOutput = std::make_unique<video::MonoscopicVideoOutput>(
        *m_videoTransmitterAdapter, m_videoEncoder, m_nvfbcCapture.get());

    // AMD pattern: audio transmitter adapter (no QoS for audio)
    m_audioTransmitterAdapter = std::make_shared<audio::TransmitterAdapter>(
        m_transport, DEFAULT_STREAM);

    // AMD pattern: AudioOutput with adapter + encoder
    if (m_audioEncoder)
    {
        m_audioOutput = std::make_shared<audio::AudioOutput>(
            *m_audioTransmitterAdapter, m_audioEncoder);
    }

    // Build encoder config (identical to Linux — NVENC CBR ULL cloud-gaming).
    const char* codecID = m_videoEncoder->GetCodecName();
    video::EncoderConfig encConfig;
    encConfig.width             = static_cast<uint32_t>(m_config.resolutionW);
    encConfig.height            = static_cast<uint32_t>(m_config.resolutionH);
    encConfig.maxWidth          = static_cast<uint32_t>(m_config.resolutionW);
    encConfig.maxHeight         = static_cast<uint32_t>(m_config.resolutionH);
    encConfig.frameRateNum      = static_cast<uint32_t>(m_config.fps);
    encConfig.frameRateDen      = 1;
    encConfig.codec             = codecID;
    // P4 + ULTRA_LOW_LATENCY is the quality/throughput balance NVENC documents
    // for game streaming. Dropping to P1 would buy frame rate by giving up
    // quality, which is the wrong trade: the throughput ceiling here is the
    // serialized submit->lock->send cycle, not the preset. That is fixed
    // properly by asynchronous encode below.
    encConfig.preset            = video::EncoderPreset::P4;
    if (const char* preset = std::getenv("NIMBUS_ENCODER_PRESET"); preset && preset[0] >= '1' && preset[0] <= '7')
        encConfig.preset = static_cast<video::EncoderPreset>(
            static_cast<int32_t>(video::EncoderPreset::P1) + (preset[0] - '1'));
    encConfig.tuning            = video::EncoderTuning::ULTRA_LOW_LATENCY;
    encConfig.rateControl       = video::RateControlMode::CBR;
    encConfig.averageBitRate    = static_cast<uint32_t>(m_config.videoBitrate);
    // Per NVIDIA SDK AppEncLowLatency.cpp: maxBitRate = averageBitRate for CBR
    encConfig.maxBitRate        = static_cast<uint32_t>(m_config.videoBitrate);
    // Per NVIDIA Video Codec SDK 13.0 Programming Guide §9: a very low VBV
    // buffer size (single frame = bitrate/framerate) is the low-latency
    // game-streaming setting, because that immediacy is what bounds latency to
    // a single frame. Enlarging it trades quality smoothing for bitrate
    // overshoot and packet loss on a constrained path.
    // 0 = auto-calculate that single frame in VideoEncodeEngine::Init().
    encConfig.vbvBufferSize     = 0;
    // NVENC_INFINITE_GOPLENGTH — periodic IDR breaks low-bitrate links;
    // error recovery is a forced IDR on the browser's PLI/FIR.
    encConfig.gopLength         = 0xFFFFFFFF;
    encConfig.bFrames           = 0;
    encConfig.enableSpatialAQ   = true;
    encConfig.enableTemporalAQ  = false;  // Disabled: extra CUDA VRAM on vGPU
    // Off: LTR needs frames marked per picture (NVENC PG §8.8) and the larger DPB
    // only serves reference invalidation (§8.13). Neither is wired up here.
    encConfig.enableLTR         = false;
    // Windows DXGI Desktop Duplication delivers a BGRA desktop image. NVENC
    // accepts it directly as NV_ENC_BUFFER_FORMAT_ARGB (word-ordered A8R8G8B8
    // with B in the lowest 8 bits == DXGI_FORMAT_B8G8R8A8_UNORM) and performs
    // the internal ARGB->NV12 colour-space conversion during encode. This is
    // the NVIDIA AppEncD3D11 path. (Linux NvFBC captures NV12 directly.)
    encConfig.inputFormat       = video::PixelFormat::ARGB;
    encConfig.enableOutputInVidmem = false;
    // NVIDIA NVENC Programming Guide §3.1: Windows supports the preferred
    // completion-event model. VideoEncodeEngine creates one event per output
    // buffer, capture submits without blocking, and its output worker waits,
    // locks with doNotWait=1, then sends the packet in submission order.
    // Linux retains its required synchronous path.
    encConfig.enableAsyncMode   = true;

    // NVENC session is DEFERRED to the capture thread (NVIDIA threading model:
    // all NVENC API calls on one thread with the CUDA context current).
    if (!m_videoOutput->Init(encConfig))
    {
        std::cerr << "[NimbusStreamServer] MonoscopicVideoOutput::Init (config store) failed\n";
        m_videoOutput.reset();
        return false;
    }

    // AMD pattern: init audio output pipeline (encoder + transport), then wire
    // the WASAPI capture callback → WebRTC PushRawAudioToSessions (direct
    // PCM → Opus → RTP). AudioOutput is not fed; see primaryCallback below.
    if (m_audioOutput && m_wasapiCapture)
    {
        // WASAPI loopback delivers S16LE interleaved PCM to match Opus/Linux.
        NAudioFormat captureFormat = NAudioFormat::S16;
        int32_t captureSampleRate = static_cast<int32_t>(m_audioCaptureRate);
        int32_t captureChannels   = static_cast<int32_t>(m_audioCaptureCh);
        int32_t captureLayout     = AudioChannelLayout::LAYOUT_STEREO;

        auto audioResult = m_audioOutput->Init(
            captureFormat, captureSampleRate, captureChannels, captureLayout,
            m_audioStreamDescriptor.GetSamplingRate(),
            m_audioStreamDescriptor.GetNumOfChannels(),
            m_audioStreamDescriptor.GetLayout(),
            m_audioStreamDescriptor.GetBitrate());

        if (audioResult != audio::Result::OK)
        {
            std::cerr << "[NimbusStreamServer] AudioOutput::Init failed\n";
            m_audioOutput.reset();
            return false;
        }

        // Audio is mandatory for the WebRTC gaming product. Resolve the
        // transport and publish BOTH capture consumers before WASAPI starts its
        // thread; installing the direct-WebRTC callback afterward is a C++ data
        // race and can leave the browser permanently video-only.
        auto webrtcTransport =
            std::dynamic_pointer_cast<transport_webrtc::WebRTCServerTransportImpl>(m_transport);
        if (!webrtcTransport)
        {
            std::cerr << "[NimbusStreamServer] WebRTC audio transport unavailable\n";
            m_audioOutput.reset();
            return false;
        }

        const auto sampleRate = m_audioCaptureRate;
        const auto channels   = m_audioCaptureCh;
        // WASAPILoopbackCapture requires a primary callback, but AudioOutput must
        // not be fed: its OpusEncoder reads the S16 bytes as float32, and WebRTC,
        // the only Windows transport, discards pre-encoded audio and encodes the
        // PCM below in GStreamer.
        auto primaryCallback = [](const uint8_t*, size_t, int64_t, int64_t) {};
        auto webrtcCallback =
            [webrtcTransport, sampleRate, channels](
                const uint8_t* data, size_t size, int64_t pts, int64_t duration) {
                // WASAPI delivers S16LE interleaved PCM; WebRTC expects the
                // TOTAL number of int16 samples, not frames-per-channel.
                const int16_t* pcmData = reinterpret_cast<const int16_t*>(data);
                const size_t interleavedSampleCount = size / sizeof(int16_t);
                if (interleavedSampleCount == 0 || channels == 0) return;
                webrtcTransport->PushRawAudioToSessions(
                    pcmData, interleavedSampleCount, sampleRate, channels);
                (void)pts;
                (void)duration;
            };

        if (!m_wasapiCapture->Init(
                sampleRate, channels, captureFormat, std::move(primaryCallback),
                std::move(webrtcCallback)))
        {
            std::cerr << "[NimbusStreamServer] WASAPI capture init failed\n";
            m_wasapiCapture.reset();
            m_audioOutput.reset();
            return false;
        }

        std::cerr << "[NimbusStreamServer] Audio: WASAPI S16 PCM → WebRTC Opus → RTP (direct)\n";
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

    // ── Latency Budget Controller (mirrors Linux InitStreamer) ───────────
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

        auto videoOut = m_videoOutput.get();
        m_latencyController->SetReconfigureCallback(
            [videoOut](const util::LatencyBudgetController::ControlOutput& output) {
                if (!videoOut) return;
                if (output.forceKeyframe)
                {
                    videoOut->ForceKeyFrame();
                }
            });

        m_avStreamer->SetLatencyController(m_latencyController);
        std::cerr << "[NimbusStreamServer] LatencyBudgetController: budget=50ms, "
                  << m_config.fps << "fps, " << (m_config.videoBitrate / 1000000) << "Mbps\n";
    }

    // Wire RTT measurement from WebRTC DataChannel ping/pong (mirrors Linux)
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

        const uint32_t fps = static_cast<uint32_t>(m_config.fps);
        const uint32_t maxFps = static_cast<uint32_t>((std::max)(m_config.maxFps, m_config.fps));
        m_avStreamer->EnableFramerateSwitching(
            fps, maxFps, video::VirtualDisplayConfig::GetVirtualDisplayRefresh(),
            [](uint32_t minHz) { return video::VirtualDisplayConfig::SetVirtualDisplayRefresh(minHz); });
        std::cerr << "[NimbusStreamServer] Live frame-rate switching: " << fps
                  << " fps now, players may pick up to " << maxFps << " fps\n";

        // HDR10 needs a 10-bit HEVC encoder. Prove it on this GPU with a real init
        // before any player is offered HDR. NIMBUS_HDR=0 turns the feature off.
        const char* hdrEnv = std::getenv("NIMBUS_HDR");
        if (!hdrEnv || hdrEnv[0] != '0')
        {
            auto hdrEncoder = std::make_shared<video::NvencHEVCEncoder>(m_cudaContext);
            video::EncoderConfig trial = encConfig;
            trial.width = trial.maxWidth = 1280;
            trial.height = trial.maxHeight = 720;
            trial.codec = hdrEncoder->GetCodecName();
            trial.inputFormat = video::PixelFormat::ABGR10;
            trial.hdrType = video::HDRType::HDR10;
            trial.bitDepth = 10;
            const bool tenBit = hdrEncoder->Init(trial);
            hdrEncoder->Terminate();
            if (tenBit)
                m_avStreamer->EnableHdr(hdrEncoder, m_videoEncoder, [](bool enable) {
                    return video::VirtualDisplayConfig::SetVirtualDisplayHdr(enable);
                });
            std::cerr << "[NimbusStreamServer] HDR10 " << (tenBit ? "available: used for players with an HDR screen"
                                                                  : "unavailable: this GPU has no 10-bit HEVC encode")
                      << "\n";
        }

        const video::ModeLimits limits = StreamModeLimits();
        const auto modes = video::VirtualDisplayConfig::ListVirtualDisplayModes();
        // Set-NimbuzDisplayModes.ps1 reads this line: only this desktop session can list the modes.
        std::cerr << "[NimbusStreamServer] Display modes:";
        for (const video::DisplayMode& mode : modes)
            for (const uint32_t hz : mode.rates) std::cerr << " " << mode.width << "x" << mode.height << "@" << hz;
        std::cerr << "\n";
        m_avStreamer->EnableResolutionSwitching(
            static_cast<uint32_t>(m_config.resolutionW), static_cast<uint32_t>(m_config.resolutionH), limits, modes,
            [](uint32_t width, uint32_t height, uint32_t minHz, uint32_t& refreshHz) {
                return video::VirtualDisplayConfig::SetVirtualDisplayMode(width, height, minHz, refreshHz);
            });
        std::cerr << "[NimbusStreamServer] Live resolution switching: " << m_config.resolutionW << "x"
                  << m_config.resolutionH << " now, " << video::UsableModes(modes, limits).size() << " of "
                  << modes.size() << " display sizes usable (plan up to " << limits.ceilingWidth << "x"
                  << limits.ceilingHeight << ", encoder up to " << limits.encoderMax << " per side)\n";
    }

    return result;
}

// ── InitControllers (AMD 1:1: Mouse + Keyboard + 4x Gamepad + Touch) ─────────
//
// AMD RemoteDesktopServerWin::InitControllers adds:
//   MouseControllerWin, KeyboardControllerWin,
//   GAME_USER_MAX_COUNT (4) x GameControllerWin, TouchScreenControllerWin.
// NVIDIA equivalents (Win*Injector) implement the same controller base classes
// and register with the same ControllerManager::AddController API.
//
//   WinMouseInjector     — SendInput MOUSEINPUT (absolute/relative, multi-monitor)
//   WinKeyboardInjector  — SendInput KEYBDINPUT (scancode + Unicode surrogate pairs)
//   WinGamepadInjector   — ViGEm virtual X360 controller (4 players)
//   WinTouchInjector     — InjectTouchInput POINTER_TOUCH_INFO

bool ServerAppWin::InitControllers()
{
    if (!ServerApp::InitControllers()) return false;
    if (!m_controllerManager) return false;

    auto mgr = m_controllerManager;

    // Mouse (AMD: MouseControllerWin)
    m_mouseInjector = std::make_shared<ctls::svr::WinMouseInjector>(mgr);
    mgr->AddController(m_mouseInjector);

    // Keyboard (AMD: KeyboardControllerWin)
    m_keyboardInjector = std::make_shared<ctls::svr::WinKeyboardInjector>(mgr);
    m_keyboardInjector->SetBlockSystemKeys(m_config.blockSystemKeys);
    if (m_config.blockSystemKeys)
        std::cerr << "[NimbusStreamServer] Game seat: Windows keys are not injected\n";
    mgr->AddController(m_keyboardInjector);

    // Resolve the attachment policy once. The ControllerManager owns slot
    // leases, target selection, and provider acknowledgement; injectors never
    // pick a default target for a global /ctrlGameN slot.
    ctls::svr::ControllerAttachmentPolicy attachmentPolicy;
    {
        std::string gt = m_config.gamepadType;
        std::transform(gt.begin(), gt.end(), gt.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (gt == "dualsense" || gt == "ds5" || gt == "ps5")
        {
            attachmentPolicy.targetPolicy = ctls::GamepadTargetType::DUALSENSE;
        }
        else if (gt == "ds4" || gt == "dualshock4" ||
            gt == "ps" || gt == "ps4" || gt == "playstation")
        {
            attachmentPolicy.targetPolicy = ctls::GamepadTargetType::DUALSHOCK4;
        }
        else if (gt == "xbox" || gt == "x360" || gt == "xbox360" || gt == "xinput")
        {
            attachmentPolicy.targetPolicy = ctls::GamepadTargetType::XBOX360;
        }
        else if (gt != "auto")
        {
            std::cerr << "[NimbusStreamServer] Unknown --gamepad-type '" << gt
                      << "'; using the safe auto policy\n";
        }

        std::string generic = m_config.genericGamepadPolicy;
        std::transform(generic.begin(), generic.end(), generic.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (generic == "x360" || generic == "xbox" || generic == "xbox360")
        {
            attachmentPolicy.genericPolicy =
                ctls::GenericGamepadPolicy::X360_COMPATIBILITY;
        }
        else if (generic != "reject")
        {
            std::cerr << "[NimbusStreamServer] Unknown --generic-gamepad-policy '"
                      << generic << "'; rejecting generic controllers\n";
        }

        std::string legacy = m_config.legacyGamepadPolicy;
        std::transform(legacy.begin(), legacy.end(), legacy.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (legacy == "reject")
        {
            attachmentPolicy.legacyPolicy = ctls::LegacyGamepadPolicy::REJECT;
        }
        else if (legacy != "x360" && legacy != "xbox" && legacy != "xbox360")
        {
            std::cerr << "[NimbusStreamServer] Unknown --legacy-gamepad-policy '"
                      << legacy << "'; retaining explicit legacy X360 compatibility\n";
        }

        attachmentPolicy.playStationAsXbox = m_config.playStationAsXbox;
        attachmentPolicy.allowDualSenseNative =
            m_config.allowDualSenseNative;
        attachmentPolicy.allowDualSenseDs4Compatibility =
            m_config.allowDualSenseDs4Compatibility;
    }
    mgr->SetGamepadAttachmentPolicy(attachmentPolicy);

    if (attachmentPolicy.targetPolicy == ctls::GamepadTargetType::DUALSENSE)
    {
        std::cerr << "[NimbusStreamServer] Gamepad attachment target policy: DualSense native\n";
    }
    else if (attachmentPolicy.targetPolicy == ctls::GamepadTargetType::DUALSHOCK4)
    {
        std::cerr << "[NimbusStreamServer] Gamepad attachment target policy: DS4 only\n";
    }
    else if (attachmentPolicy.targetPolicy == ctls::GamepadTargetType::XBOX360)
    {
        std::cerr << "[NimbusStreamServer] Gamepad attachment target policy: Xbox only\n";
    }
    else
    {
        std::cerr << "[NimbusStreamServer] Gamepad attachment target policy: auto "
                     "(PlayStation as "
                  << (attachmentPolicy.playStationAsXbox ? "xbox" : "native")
                  << "; DualSense native="
                  << (attachmentPolicy.allowDualSenseNative ? "on" : "off")
                  << ", DS4 fallback="
                  << (attachmentPolicy.allowDualSenseDs4Compatibility ? "on" : "off")
                  << "; generic="
                  << (attachmentPolicy.genericPolicy ==
                      ctls::GenericGamepadPolicy::X360_COMPATIBILITY ? "x360" : "reject")
                  << ")\n";
    }

    // Game controllers — 4 players (AMD: GAME_USER_MAX_COUNT x GameControllerWin)
    for (int8_t i = 0; i < GAME_USER_MAX_COUNT; ++i)
    {
        m_gamepadInjectors[i] = std::make_shared<ctls::svr::WinGamepadInjector>(mgr, i);
        mgr->AddController(m_gamepadInjectors[i]);
    }

    // Touch screen (AMD: TouchScreenControllerWin)
    m_touchInjector = std::make_shared<ctls::svr::WinTouchInjector>(mgr);
    mgr->AddController(m_touchInjector);

        std::cerr << "[NimbusStreamServer] Controllers: SendInput mouse + keyboard, "
              << static_cast<int>(GAME_USER_MAX_COUNT)
              << "x leased virtual-gamepad slot (DualSense HID, LegacyVigem fallback), touch\n";
    return true;
}

// ── Game detection ───────────────────────────────────────────────────────────

namespace
{
    // The program name of a game running on this desktop, or "".
    std::string FindRunningGame()
    {
        DWORD desktop = 0;
        wchar_t windows[MAX_PATH] = {};
        if (!ProcessIdToSessionId(GetCurrentProcessId(), &desktop) || GetSystemWindowsDirectoryW(windows, MAX_PATH) == 0)
            return {};
        const char systemDrive = static_cast<char>(std::tolower(static_cast<unsigned char>(windows[0])));

        const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE) return {};
        std::string game;
        PROCESSENTRY32W entry = {};
        entry.dwSize = sizeof(entry);
        for (BOOL more = Process32FirstW(snapshot, &entry); more && game.empty(); more = Process32NextW(snapshot, &entry))
        {
            DWORD owner = 0;
            if (!ProcessIdToSessionId(entry.th32ProcessID, &owner) || owner != desktop) continue;
            // Allowed for games protected by an anti-cheat driver too.
            const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
            if (!process) continue;
            wchar_t path[2048];
            DWORD length = static_cast<DWORD>(std::size(path));
            char utf8[4096] = {};
            if (QueryFullProcessImageNameW(process, 0, path, &length) &&
                WideCharToMultiByte(CP_UTF8, 0, path, -1, utf8, sizeof(utf8), nullptr, nullptr) > 0 &&
                util::seat::IsGameProgram(utf8, systemDrive))
                game = std::string(utf8).substr(std::string(utf8).find_last_of('\\') + 1);
            CloseHandle(process);
        }
        CloseHandle(snapshot);
        return game;
    }
}

void ServerAppWin::PollGame()
{
    using util::seat::GameState;
    const auto now = std::chrono::steady_clock::now();
    if (m_config.gameStartTimeoutS <= 0 || now - m_lastGamePoll < std::chrono::seconds(1)) return;
    m_lastGamePoll = now;

    const auto webrtc = std::dynamic_pointer_cast<transport_webrtc::WebRTCServerTransportImpl>(m_transport);
    const std::string player = webrtc ? webrtc->GetGameClientID() : std::string();
    if (player.empty()) return;

    const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    m_gameWatch.Begin(player, nowMs, int64_t{m_config.gameStartTimeoutS} * 1000);
    const std::string game = FindRunningGame();
    if (m_gameWatch.Update(nowMs, !game.empty()))
    {
        const GameState state = m_gameWatch.State();
        std::cerr << "[NimbusStreamServer] "
                  << (state == GameState::RUNNING ? "Game detected: " + game
                      : state == GameState::WAITING ? std::string("The game was closed")
                                                    : "No game for " + std::to_string(m_config.gameStartTimeoutS) +
                                                          " s, ending the session") << "\n";
        if (state == GameState::TIMED_OUT) m_gameTimedOutAt = now;
    }
    const auto message = m_gameWatch.Message(nowMs);
    webrtc->BroadcastControlMessage(message.data(), message.size());

    // The page gets a moment to show why.
    if (m_gameWatch.State() == GameState::TIMED_OUT && now - m_gameTimedOutAt >= std::chrono::seconds(5))
        webrtc->DisconnectAllSessions();
}

// ── RunServer ────────────────────────────────────────────────────────────────

bool ServerAppWin::RunServer()
{
    std::cerr << "[NimbusStreamServer] Server running on port " << m_port
              << ". Press Ctrl+C to stop.\n";

    while (!s_ctrlReceived.load())
    {
        PollSeatState();
        PollGame();
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }

    std::cerr << "[NimbusStreamServer] Shutdown requested, stopping...\n";
    return true;
}

} // namespace nsdk

#endif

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
// AMD ref: samples/RemoteDesktopServer/RemoteDesktopServerWin.{h,cpp}
// AMD pattern (followed 1:1):
//   - OnAppInit:        DXGI device + AMFContext (NVIDIA: DXGI adapter + CUDA context)
//   - InitVideoCapture: AMFDisplayCapture/Desktop Duplication (NVIDIA: NvFBC session)
//   - InitVideoCodec:   GPUEncoderH264/HEVC/AV1 (NVIDIA: NvencH264/HEVC/AV1Encoder)
//   - InitStreamer:     create adapters, output, QoS, init AVStreamer (AMD 1:1)
//   - InitControllers:  MouseControllerWin + KeyboardControllerWin + 4x GameControllerWin
//                       + TouchScreenControllerWin (NVIDIA: Win*Injector equivalents)
//   - NO capture thread here — that lives in AVStreamer (AMD pattern)

#pragma once

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "ServerApp.h"
#include "sdk/util/seat/GameWatch.h"
#include <chrono>
#include "sdk/video/StreamModePolicy.h"

#include <cuda.h>
#include <windows.h>
#include <dxgi.h>
#include <atomic>
#include <memory>

// Forward declare WASAPILoopbackCapture — Windows system-audio loopback
// (Windows equivalent of ALSADirectCapture/PulseAudioCapture on Linux).
namespace nsdk::audio { class WASAPILoopbackCapture; }

// Forward declare controller injectors (avoid pulling <windows.h>-heavy
// injector headers into this header — included in ServerAppWin.cpp instead).
namespace nsdk::ctls::svr {
    class WinMouseInjector;
    class WinKeyboardInjector;
    class WinGamepadInjector;
    class WinTouchInjector;
}

// Forward declare LatencyBudgetController (matches ServerAppLinux)
namespace nsdk::util { class LatencyBudgetController; }

namespace nsdk
{
    class ServerAppWin : public ServerApp
    {
    public:
        ServerAppWin();
        virtual ~ServerAppWin();

        virtual bool RunServer() override;

    protected:
        virtual bool OnAppInit() override;
        virtual void OnAppTerminate() override;

        virtual bool InitVideoCapture() override;
        virtual void TerminateVideoCapture() override;

        virtual bool InitVideoCodec() override;
        virtual void TerminateVideoCodec() override;

        virtual bool InitAudioCapture() override;
        virtual void TerminateAudioCapture() override;

        virtual bool InitAudioCodec() override;

        virtual bool InitStreamer() override;

        virtual bool InitControllers() override;

    private:
        // DXGI adapter enumeration (AMD: DeviceDX11/DeviceDX12 init)
        bool InitDXGI();
        void TerminateDXGI();

        // CUDA context creation from the NVIDIA DXGI adapter (AMD: InitDX→AMFContext)
        bool InitCUDA();
        void TerminateCUDA();

        // Plan ceiling and codec limit for picture sizes.
        video::ModeLimits StreamModeLimits() const;

        // A game session without a running game ends (sdk/util/seat/GameWatch.h).
        void PollGame();
        util::seat::GameWatch                   m_gameWatch;
        std::chrono::steady_clock::time_point   m_lastGamePoll{};
        std::chrono::steady_clock::time_point   m_gameTimedOutAt{};

        static BOOL WINAPI ConsoleCtrlHandler(DWORD ctrlType);

    private:
        // DXGI device selection (AMD: m_DeviceDX11/m_DeviceDX12 + m_Context)
        IDXGIFactory1*          m_dxgiFactory = nullptr;
        IDXGIAdapter1*          m_dxgiAdapter = nullptr;
        LUID                    m_nvidiaLuid  = {};
        bool                    m_haveLuid    = false;

        // CUDA context (NVIDIA equivalent of AMD's AMFContext) — floating,
        // shared with NvFBC capture and NVENC encoder for zero-copy.
        int                     m_cudaDevice  = 0;
        CUcontext               m_cudaContext = nullptr;

        // NvFBC capture (owned here, ref held by AVStreamer) — mirrors Linux.
        std::unique_ptr<video::NvFBCCapture>    m_nvfbcCapture;

        // WASAPI loopback capture (Windows-native system audio).
        // Created in InitAudioCapture, wired to AudioOutput in InitStreamer
        // (two-phase, matching the AMD/Linux pattern).
        std::shared_ptr<audio::WASAPILoopbackCapture>   m_wasapiCapture;
        uint32_t                m_audioCaptureRate = 48000;
        uint32_t                m_audioCaptureCh   = 2;

        // Controller injectors (AMD: MouseControllerWin, KeyboardControllerWin,
        // 4x GameControllerWin, TouchScreenControllerWin). Stored for cleanup.
        std::shared_ptr<ctls::svr::WinMouseInjector>        m_mouseInjector;
        std::shared_ptr<ctls::svr::WinKeyboardInjector>     m_keyboardInjector;
        std::shared_ptr<ctls::svr::WinGamepadInjector>      m_gamepadInjectors[4];
        std::shared_ptr<ctls::svr::WinTouchInjector>        m_touchInjector;

        // Latency Budget Controller (shared with AVStreamer) — mirrors Linux.
        std::shared_ptr<util::LatencyBudgetController>  m_latencyController;

        static std::atomic<bool> s_ctrlReceived;
    };

} // namespace nsdk

#endif

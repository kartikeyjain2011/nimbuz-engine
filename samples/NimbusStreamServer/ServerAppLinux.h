// MIT License — Copyright (c) 2025 NimbusPlay
//
// ServerAppLinux — Linux platform subclass
//
// AMD ref: samples/RemoteDesktopServer/RemoteDesktopServerLinux.h
// AMD pattern: overrides OnAppInit (X11/CUDA), InitVideoCapture (NvFBC),
//              InitControllers (uinput), InitStreamer (pipeline wiring)
// Capture thread lives in AVStreamer, not here.

#pragma once

#ifndef _WIN32

#include "ServerApp.h"

#include <cuda.h>
#include <X11/Xlib.h>
#include <atomic>
#include <memory>

// Forward declare ALSADirectCapture — zero-middleman audio (no PulseAudio/PipeWire daemon)
namespace nsdk::audio { class ALSADirectCapture; }
// Forward declare controller injectors (avoid pulling uinput headers into header)
namespace nsdk::ctls::svr {
    class UinputMouseInjector;
    class UinputKeyboardInjector;
    class UinputGamepadInjector;
}
#ifdef NSDK_USE_INPUTTINO
namespace nsdk::ctls::svr { class InputtinoGamepadInjector; }
#endif
// Forward declare LatencyBudgetController
namespace nsdk::util { class LatencyBudgetController; }

namespace nsdk
{
    class ServerAppLinux : public ServerApp
    {
    public:
        ServerAppLinux();
        virtual ~ServerAppLinux();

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
        bool InitCUDA();
        void TerminateCUDA();

        bool InitX11Display();
        void TerminateX11Display();

        static void SignalHandler(int signum);

    private:
        Display*                m_display           = nullptr;
        int                     m_cudaDevice        = 0;
        CUcontext               m_cudaContext        = nullptr;

        // NvFBC capture (owned here, ref held by AVStreamer)
        std::unique_ptr<video::NvFBCCapture>    m_nvfbcCapture;

        // ALSA direct capture — zero middlemen (no PulseAudio/PipeWire daemon)
        // snd-dummy kernel module → ALSA snd_pcm_readi → our process
        std::shared_ptr<audio::ALSADirectCapture>   m_alsaCapture;
        // Deferred init config (stored as plain members to avoid incomplete type)
        uint32_t    m_audioCaptureRate = 48000;
        uint32_t    m_audioCaptureCh   = 2;

        // Controller injectors (stored for proper cleanup on shutdown)
        std::shared_ptr<ctls::svr::UinputMouseInjector>     m_mouseInjector;
        std::shared_ptr<ctls::svr::UinputKeyboardInjector>  m_keyboardInjector;
        std::shared_ptr<ctls::svr::UinputGamepadInjector>   m_gamepadInjector;

#ifdef NSDK_USE_INPUTTINO
        // Enterprise gamepad via inputtino (PS5 DualSense / Xbox / Switch)
        std::unique_ptr<ctls::svr::InputtinoGamepadInjector> m_inputtinoGamepad;
#endif

        // Latency Budget Controller (shared with AVStreamer)
        std::shared_ptr<util::LatencyBudgetController>  m_latencyController;

        static std::atomic<bool> s_signalReceived;
    };

} // namespace nsdk

#endif

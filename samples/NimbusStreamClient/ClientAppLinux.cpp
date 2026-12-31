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
// ClientAppLinux.cpp — Linux platform: CUDA + NVDEC + PulseAudio + evdev
//
// AMD ref: samples/SimpleStreamingClient/SimpleStreamingClientLinux.cpp
// AMD pattern (followed 1:1):
//   - OnAppInit: X11 display + CUDA context + presenter + AV sync
//   - InitPresenter: VideoReceiverPipelinePC (NVDEC) + PulseAudioPresenter
//   - InitControllers: evdev keyboard + mouse + gamepad capture
//   - RunMessageLoop: X11 event loop with input forwarding
//

#ifndef _WIN32

#include "ClientAppLinux.h"

#include "sdk/video/VideoReceiverPipelinePC.h"
#include "sdk/audio/linux/PulseAudioPresenter.h"
#include "sdk/controllers/client/lnx/EvdevMouseCapture.h"
#include "sdk/controllers/client/lnx/EvdevKeyboardCapture.h"
#include "sdk/controllers/client/lnx/EvdevGamepadCapture.h"

#include <iostream>
#include <fstream>
#include <algorithm>
#include <dirent.h>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include <linux/input.h>
#include <libevdev-1.0/libevdev/libevdev.h>
#include <X11/Xatom.h>
#include <X11/XKBlib.h>
#include <thread>
#include <chrono>

namespace nsdk
{

using namespace transport_common;

ClientAppLinux::ClientAppLinux(const char** /*cmdLine*/)
{
    XInitThreads();
    m_display = XOpenDisplay(nullptr);
}

ClientAppLinux::~ClientAppLinux()
{
    Terminate();
    if (m_display != nullptr)
    {
        XCloseDisplay(m_display);
        m_display = nullptr;
    }
}

// ── OnAppInit ────────────────────────────────────────────────────────────────
// AMD pattern: init platform (X11 + GPU context), then create presenter + AV sync
// These must be created before InitVideo/InitAudio in the base class Init() sequence.

bool ClientAppLinux::OnAppInit()
{
    if (ClientApp::OnAppInit() != true)
    {
        return false;
    }

    if (m_display == nullptr)
    {
        std::cerr << "[NimbusStreamClient] Cannot open X11 display. "
                  << "Ensure DISPLAY is set and an X server is running.\n";
        return false;
    }

    // Check XInput2 extension for touch and raw input
    {
        int ev = 0, err = 0;
        if (!XQueryExtension(m_display, "XInputExtension", &m_xiOpcode, &ev, &err))
        {
            std::cerr << "[NimbusStreamClient] Warning: XInput extension not available\n";
        }
        else
        {
            int major = 2, minor = 3;
            if (XIQueryVersion(m_display, &major, &minor) != Success)
            {
                std::cerr << "[NimbusStreamClient] Warning: XI2 not supported (have "
                          << major << "." << minor << ")\n";
            }
        }
    }

    if (InitX11Window() != true)
    {
        std::cerr << "[NimbusStreamClient] Failed to create X11 window\n";
        return false;
    }

    // Initialize CUDA context for NVDEC
    if (!InitCUDA())
    {
        std::cerr << "[NimbusStreamClient] Failed to initialize CUDA — NVDEC decode unavailable\n";
        return false;
    }

    // Create AV synchronizer (needed by both video and audio pipelines)
    m_avSynchronizer = util::AVSynchronizer::Ptr(new util::AVSynchronizer());
    util::AVSynchronizer::Config syncConfig;
    syncConfig.syncToleranceUs = 40'000;   // ±40ms
    syncConfig.maxDriftUs      = 200'000;  // 200ms hard reset
    syncConfig.dropThresholdUs = 80'000;   // Drop frames >80ms late
    syncConfig.audioIsMaster   = true;
    m_avSynchronizer->Init(syncConfig);

    // Create video pipeline (NVDEC decode) — needed before InitVideo()
    InitPresenter();

    return true;
}

void ClientAppLinux::OnAppTerminate()
{
    TerminatePresenter();
    TerminateCUDA();
    TerminateX11Window();
    ClientApp::OnAppTerminate();
}

// ── CUDA Context ─────────────────────────────────────────────────────────────
// Same pattern as ServerAppLinux — floating CUDA context for NVDEC

bool ClientAppLinux::InitCUDA()
{
    CUresult res = cuInit(0);
    if (res != CUDA_SUCCESS)
    {
        const char* err = nullptr;
        cuGetErrorString(res, &err);
        std::cerr << "[NimbusStreamClient] cuInit failed: " << (err ? err : "?") << "\n";
        return false;
    }

    int deviceCount = 0;
    cuDeviceGetCount(&deviceCount);
    if (deviceCount == 0)
    {
        std::cerr << "[NimbusStreamClient] No CUDA devices found\n";
        return false;
    }

    CUdevice device;
    cuDeviceGet(&device, 0);

    char name[256] = {};
    cuDeviceGetName(name, sizeof(name), device);
    size_t mem = 0;
    cuDeviceTotalMem(&mem, device);
    std::cerr << "[NimbusStreamClient] GPU: " << name
              << " (" << (mem / (1024 * 1024)) << " MB)\n";

    res = cuCtxCreate(&m_cudaContext, CU_CTX_SCHED_BLOCKING_SYNC, device);
    if (res != CUDA_SUCCESS)
    {
        const char* err = nullptr;
        cuGetErrorString(res, &err);
        std::cerr << "[NimbusStreamClient] cuCtxCreate failed: " << (err ? err : "?") << "\n";
        return false;
    }

    // Float the context (AMD pattern — not bound to any thread)
    CUcontext dummy;
    cuCtxPopCurrent(&dummy);

    std::cerr << "[NimbusStreamClient] CUDA context created (floating)\n";
    return true;
}

void ClientAppLinux::TerminateCUDA()
{
    if (m_cudaContext != nullptr)
    {
        cuCtxDestroy(m_cudaContext);
        m_cudaContext = nullptr;
    }
}

// ── X11 Window ───────────────────────────────────────────────────────────────

bool ClientAppLinux::InitX11Window()
{
    int screenNum = DefaultScreen(m_display);
    Window root = DefaultRootWindow(m_display);

    XWindowAttributes rootAttr = {};
    XGetWindowAttributes(m_display, root, &rootAttr);

    m_window = XCreateSimpleWindow(
        m_display, root,
        0, 0, rootAttr.width, rootAttr.height,
        0, BlackPixel(m_display, screenNum), BlackPixel(m_display, screenNum));

    if (m_window == 0)
    {
        return false;
    }

    // Select input events
    XSelectInput(m_display, m_window,
        ExposureMask | KeyPressMask | KeyReleaseMask |
        StructureNotifyMask | ButtonPressMask | ButtonReleaseMask |
        PointerMotionMask | FocusChangeMask);

    // Set fullscreen if configured
    if (m_config.fullscreen)
    {
        Atom wmState = XInternAtom(m_display, "_NET_WM_STATE", True);
        Atom wmFullscreen = XInternAtom(m_display, "_NET_WM_STATE_FULLSCREEN", True);
        XChangeProperty(m_display, m_window, wmState, XA_ATOM, 32,
            PropModeReplace, reinterpret_cast<unsigned char*>(&wmFullscreen), 1);
    }

    // Register for XInput2 touch events
    if (m_xiOpcode != 0)
    {
        unsigned char maskBits[4] = {0};
        XIEventMask mask = {};
        mask.deviceid = XIAllDevices;
        mask.mask_len = XIMaskLen(XI_TouchEnd);
        mask.mask = maskBits;
        XISetMask(mask.mask, XI_TouchBegin);
        XISetMask(mask.mask, XI_TouchUpdate);
        XISetMask(mask.mask, XI_TouchEnd);
        XISetMask(mask.mask, XI_RawMotion);
        XISelectEvents(m_display, root, &mask, 1);
    }

    // Handle window close
    m_wmDeleteWindow = XInternAtom(m_display, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(m_display, m_window, &m_wmDeleteWindow, 1);

    // Disable key autorepeat
    XkbSetDetectableAutoRepeat(m_display, True, nullptr);

    // Grab pointer for relative mouse input
    XGrabPointer(m_display, m_window, False,
        ButtonPressMask | ButtonReleaseMask | PointerMotionMask | FocusChangeMask,
        GrabModeAsync, GrabModeAsync, m_window, None, CurrentTime);

    XMapWindow(m_display, m_window);
    XStoreName(m_display, m_window, "NimbusStreamClient");

    m_presenterWidth = static_cast<uint32_t>(rootAttr.width);
    m_presenterHeight = static_cast<uint32_t>(rootAttr.height);

    std::cerr << "[NimbusStreamClient] X11 window created: "
              << m_presenterWidth << "x" << m_presenterHeight << "\n";
    return true;
}

void ClientAppLinux::TerminateX11Window()
{
    if (m_window != 0 && m_display != nullptr)
    {
        XUngrabPointer(m_display, CurrentTime);
        XDestroyWindow(m_display, m_window);
        m_window = 0;
    }
}

// ── InitPresenter ────────────────────────────────────────────────────────────
// Creates the video and audio pipelines that the base class InitVideo/InitAudio
// methods expect to find already created.
//
// AMD pattern: platform subclass creates presenter + pipeline in OnAppInit,
// base class InitVideo/InitAudio creates dispatchers and wires them.

void ClientAppLinux::InitPresenter()
{
    // ── Video: NVDEC decode pipeline ──
    // VideoReceiverPipelinePC wraps MonoscopicVideoInput (NVDEC decoder).
    // The actual decoder is created lazily when OnInputChanged() receives
    // the codec init block from the server.
    if (m_cudaContext != nullptr)
    {
        m_videoPipeline = std::make_shared<video::VideoReceiverPipelinePC>(m_cudaContext);
        if (!m_videoPipeline->Init(m_config.preserveAspect))
        {
            std::cerr << "[NimbusStreamClient] VideoReceiverPipelinePC::Init failed\n";
            m_videoPipeline.reset();
        }
        else
        {
            std::cerr << "[NimbusStreamClient] NVDEC video pipeline created\n";
        }
    }

    // ── Audio: PulseAudio presenter ──
    // Opus decoder outputs S16LE PCM at 48kHz stereo — match that here.
    audio::PulseAudioPresenter::Config paConfig;
    paConfig.sampleRate = 48000;
    paConfig.channels   = 2;
    paConfig.format     = PA_SAMPLE_S16LE;

    m_audioPresenterPtr = audio::AudioPresenter::Ptr(
        new audio::PulseAudioPresenter(paConfig));

    std::cerr << "[NimbusStreamClient] PulseAudio presenter created (48kHz stereo S16LE)\n";
}

void ClientAppLinux::TerminatePresenter()
{
    m_avSynchronizer.reset();
    m_audioPresenterPtr.reset();
    m_audioPresenter = nullptr;
    m_videoPresenter = nullptr;
}

// ── InitControllers (REQ-4) ──────────────────────────────────────────────────
// AMD ref: SimpleStreamingClientLinux::InitControllers()
// Pattern:
//   1. Call base class InitControllers (creates ControllerManager + MouseCursor)
//   2. Scan /dev/input/event* for input devices
//   3. Create EvdevKeyboardCapture, EvdevMouseCapture, EvdevGamepadCapture
//   4. Add to controller manager

bool ClientAppLinux::InitControllers()
{
    if (ClientApp::InitControllers() != true)
    {
        return false;
    }

    if (m_controllerManager == nullptr)
    {
        return false;
    }

    // Scan /dev/input/ for evdev devices
    // AMD pattern: enumerate devices, create controller for each type
    const char* inputDir = "/dev/input";
    DIR* dir = opendir(inputDir);
    if (dir == nullptr)
    {
        std::cerr << "[NimbusStreamClient] Cannot open " << inputDir
                  << " — input capture disabled\n";
        return true;  // Non-fatal: client works without input
    }

    bool foundKeyboard = false;
    bool foundMouse = false;
    int gamepadIndex = 0;

    struct dirent* entry = nullptr;
    while ((entry = readdir(dir)) != nullptr)
    {
        // Only look at event* devices
        if (strncmp(entry->d_name, "event", 5) != 0)
            continue;

        std::string devicePath = std::string(inputDir) + "/" + entry->d_name;

        // Try to open and identify the device
        int fd = open(devicePath.c_str(), O_RDONLY | O_NONBLOCK);
        if (fd < 0)
            continue;

        struct libevdev* dev = nullptr;
        if (libevdev_new_from_fd(fd, &dev) < 0)
        {
            close(fd);
            continue;
        }

        bool hasKeys = libevdev_has_event_type(dev, EV_KEY);
        bool hasRel  = libevdev_has_event_type(dev, EV_REL);
        bool hasAbs  = libevdev_has_event_type(dev, EV_ABS);

        // Keyboard: has EV_KEY with letter keys, no EV_REL/EV_ABS
        if (hasKeys && !hasRel && !hasAbs &&
            libevdev_has_event_code(dev, EV_KEY, KEY_A) && !foundKeyboard)
        {
            auto kbd = std::make_shared<ctls::EvdevKeyboardCapture>(
                m_controllerManager, devicePath.c_str());
            m_controllerManager->AddController(kbd);
            kbd->StartCapture();
            foundKeyboard = true;
            std::cerr << "[NimbusStreamClient] Keyboard: " << libevdev_get_name(dev)
                      << " (" << devicePath << ")\n";
        }
        // Mouse: has EV_REL with REL_X/REL_Y
        else if (hasRel &&
                 libevdev_has_event_code(dev, EV_REL, REL_X) &&
                 libevdev_has_event_code(dev, EV_REL, REL_Y) && !foundMouse)
        {
            auto mouse = std::make_shared<ctls::EvdevMouseCapture>(
                m_controllerManager, devicePath.c_str());
            m_controllerManager->AddController(mouse);
            mouse->StartCapture();
            foundMouse = true;
            std::cerr << "[NimbusStreamClient] Mouse: " << libevdev_get_name(dev)
                      << " (" << devicePath << ")\n";
        }
        // Gamepad: has EV_ABS with ABS_X/ABS_Y and gamepad buttons
        else if (hasAbs &&
                 libevdev_has_event_code(dev, EV_ABS, ABS_X) &&
                 libevdev_has_event_code(dev, EV_KEY, BTN_GAMEPAD))
        {
            auto gamepad = std::make_shared<ctls::EvdevGamepadCapture>(
                m_controllerManager, devicePath.c_str(), gamepadIndex);
            m_controllerManager->AddController(gamepad);
            gamepad->StartCapture();
            std::cerr << "[NimbusStreamClient] Gamepad " << gamepadIndex << ": "
                      << libevdev_get_name(dev) << " (" << devicePath << ")\n";
            gamepadIndex++;
        }

        libevdev_free(dev);
        close(fd);
    }

    closedir(dir);

    if (!foundKeyboard)
        std::cerr << "[NimbusStreamClient] Warning: no keyboard device found\n";
    if (!foundMouse)
        std::cerr << "[NimbusStreamClient] Warning: no mouse device found\n";

    std::cerr << "[NimbusStreamClient] Linux controllers: "
              << (foundKeyboard ? "kbd " : "")
              << (foundMouse ? "mouse " : "")
              << (gamepadIndex > 0 ? std::to_string(gamepadIndex) + " gamepad(s)" : "")
              << "\n";

    return true;
}

// ── ProcessX11Event ──────────────────────────────────────────────────────────
// Forward X11 input events to the controller manager for transport to server.

void ClientAppLinux::ProcessX11Event(XEvent& event)
{
    if (m_controllerManager != nullptr)
    {
        if (event.type == GenericEvent)
        {
            // XInput2 events (touch, raw motion)
            m_controllerManager->ProcessExtMessage(&event);
        }
        else
        {
            // Standard X11 events (key, button, motion)
            m_controllerManager->ProcessMessage(&event);
        }
    }
}

// ── RunMessageLoop ───────────────────────────────────────────────────────────

void ClientAppLinux::RunMessageLoop()
{
    if (m_display == nullptr || m_window == 0)
    {
        std::cerr << "[NimbusStreamClient] Cannot run message loop: no display/window\n";
        return;
    }

    std::cerr << "[NimbusStreamClient] Entering event loop...\n";

    XEvent event = {};
    bool running = true;

    while (running)
    {
        XLockDisplay(m_display);
        while (XPending(m_display) != 0)
        {
            XNextEvent(m_display, &event);

            switch (event.type)
            {
            case Expose:
                break;

            case KeyPress:
            case KeyRelease:
            case ButtonPress:
            case ButtonRelease:
            case MotionNotify:
                ProcessX11Event(event);
                break;

            case GenericEvent:
                if (XGetEventData(m_display, &event.xcookie))
                {
                    if (event.xcookie.extension == m_xiOpcode)
                    {
                        ProcessX11Event(event);
                    }
                    XFreeEventData(m_display, &event.xcookie);
                }
                break;

            case ConfigureNotify:
                {
                    XConfigureEvent& xce = event.xconfigure;
                    if (static_cast<uint32_t>(xce.width) != m_presenterWidth ||
                        static_cast<uint32_t>(xce.height) != m_presenterHeight)
                    {
                        m_presenterWidth = static_cast<uint32_t>(xce.width);
                        m_presenterHeight = static_cast<uint32_t>(xce.height);
                        std::cerr << "[NimbusStreamClient] Window resized: "
                                  << m_presenterWidth << "x" << m_presenterHeight << "\n";
                    }
                }
                break;

            case ClientMessage:
                if (static_cast<Atom>(event.xclient.data.l[0]) == m_wmDeleteWindow)
                {
                    running = false;
                }
                break;

            case FocusIn:
                XGrabPointer(m_display, m_window, False,
                    ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
                    GrabModeAsync, GrabModeAsync, m_window, None, CurrentTime);
                break;

            case FocusOut:
                XUngrabPointer(m_display, CurrentTime);
                // Release modifier keys when losing focus (AMD pattern)
                if (m_controllerManager != nullptr)
                {
                    m_controllerManager->ReleaseModifiers();
                }
                break;

            default:
                break;
            }
        }
        XUnlockDisplay(m_display);

        // Brief sleep to avoid busy-waiting (AMD uses amf_sleep(1))
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    std::cerr << "[NimbusStreamClient] Event loop exited\n";
}

// ── GenerateDeviceID ─────────────────────────────────────────────────────────

std::string ClientAppLinux::GenerateDeviceID() const
{
    std::ifstream uuidFile("/proc/sys/kernel/random/uuid");
    std::string uuid;
    if (uuidFile.is_open())
    {
        std::getline(uuidFile, uuid);
        uuid.erase(std::remove(uuid.begin(), uuid.end(), '\n'), uuid.end());
    }
    if (uuid.empty())
    {
        uuid = "nimbus-client-linux-default";
    }
    return uuid;
}

} // namespace nsdk

#endif

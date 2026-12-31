/*
 * NimbusStream SDK — Linux evdev Keyboard Capture (Client)
 * AMD ref: controllers/client/lnx/KeyboardControllerLnx.h
 * Namespace: nsdk::ctls
 *
 * Opens keyboard device via libevdev. Reads EV_KEY events and maps
 * Linux keycodes to Windows scancodes for cross-platform transport.
 * Sends DEVICE_KEYBOARD_KEYS events.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#if defined(__linux__) && !defined(__ANDROID__)

#include "../KeyboardController.h"
#include <libevdev-1.0/libevdev/libevdev.h>
#include <thread>
#include <atomic>

namespace nsdk::ctls
{
    class EvdevKeyboardCapture : public KeyboardController
    {
    public:
        EvdevKeyboardCapture(ControllerManagerPtr pControllerManager, const char* devicePath);
        virtual ~EvdevKeyboardCapture();

        void StartCapture();
        void StopCapture();
        void ReleaseModifiers() override;

    private:
        void CaptureThreadFunc();
        void ProcessKeyEvent(const struct input_event& ev);

        std::string             m_DevicePath;
        struct libevdev*        m_pDev = nullptr;
        int                     m_Fd = -1;
        std::thread             m_CaptureThread;
        std::atomic<bool>       m_bRunning{false};
    };

} // namespace nsdk::ctls

#endif // __linux__ && !__ANDROID__

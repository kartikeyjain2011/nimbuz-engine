/*
 * NimbusStream SDK — Linux evdev Mouse Capture (Client)
 * AMD ref: controllers/client/lnx/MouseControllerLnx.h
 * Namespace: nsdk::ctls
 *
 * Opens /dev/input/event* mouse devices via libevdev.
 * Reads EV_REL (REL_X, REL_Y, REL_WHEEL) and EV_KEY (BTN_LEFT, BTN_RIGHT, BTN_MIDDLE).
 * Sends DEVICE_MOUSE_POS and button events through transport.
 * Detects Wayland via WAYLAND_DISPLAY env var.
 * Tracks absolute position for server cursor rendering.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#if defined(__linux__) && !defined(__ANDROID__)

#include "../MouseController.h"
#include <libevdev-1.0/libevdev/libevdev.h>
#include <atomic>
#include <thread>

namespace nsdk::ctls
{
    class EvdevMouseCapture : public MouseController
    {
    public:
        EvdevMouseCapture(ControllerManagerPtr pControllerManager, const char* devicePath);
        virtual ~EvdevMouseCapture();

        Float2D GetMousePosition() const override;
        bool    IsButtonDown(int button) const override;

        void StartCapture();
        void StopCapture();

        bool IsWayland() const;

    protected:
        void UpdateFromServer() override;

    private:
        void CaptureThreadFunc();
        void ProcessEvent(const struct input_event& ev);
        bool ProcessServerCursorUpdate(const Float2D& position);

        std::string             m_DevicePath;
        struct libevdev*        m_pDev = nullptr;
        int                     m_Fd = -1;
        std::thread             m_CaptureThread;
        std::atomic<bool>       m_bRunning{false};

        // Relative motion accumulator
        float                   m_AccumX = 0.0f;
        float                   m_AccumY = 0.0f;

        // Absolute position tracking
        float                   m_AbsoluteX = 0.0f;
        float                   m_AbsoluteY = 0.0f;

        // Button state
        bool                    m_ButtonState[3] = {};

        // Wayland detection (AMD pattern)
        bool                    m_bWayland = false;

        // Server cursor position (for client-side cursor rendering)
        float                   m_ServerCursorX = 0.0f;
        float                   m_ServerCursorY = 0.0f;
        bool                    m_bHasServerCursor = false;
    };

} // namespace nsdk::ctls

#endif // __linux__ && !__ANDROID__

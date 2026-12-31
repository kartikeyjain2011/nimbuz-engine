/*
 * NimbusStream SDK — Windows SendInput Mouse Injector (Server)
 * AMD ref: controllers/server/win/MouseControllerWinSvr.h
 * Namespace: nsdk::ctls::svr
 *
 * Uses SendInput with MOUSEINPUT for absolute/relative mouse injection.
 * Handles multi-monitor cursor position scaling.
 * Includes GetDesktopRect, GetMousePosition, GetCursorInfo for full
 * cursor tracking and bitmap capture.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32

#include "../MouseControllerSvr.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <string>

namespace nsdk::ctls::svr
{
    class WinMouseInjector : public MouseController
    {
    public:
        explicit WinMouseInjector(ControllerManagerPtr pControllerManager);
        virtual ~WinMouseInjector() = default;

    protected:
        Size GetScreenSize() const override;
        void GetDesktopRect(Rect& rect) const override;
        bool GetMousePosition(Point& pos) const override;
        bool GetCursorInfo(CursorInfo& info) const override;
        void SendMouseInput(Float2D position, bool isAbsolute) override;
        void SendMouseButtonInput(MouseButton button, bool isDown) override;
        void SendMouseWheelInput(int64_t distance) override;
        void SendMouseHWheelInput(int64_t distance) override;

    private:
        Float2D m_virtualMouseReminder{0.0f, 0.0f};

        // ── NimbusHid virtual-HID path ──────────────────────────────────────
        // When the NimbusHid driver is installed, buttons / relative move /
        // wheel are injected as a real HID mouse (all sessions). Absolute move
        // stays on SendInput (the HID mouse is relative-only). Falls back to
        // SendInput entirely when the driver is unavailable.
        uint8_t m_hidButtons = 0;

        // The current thread must keep its OpenInputDesktop handle alive while
        // it is bound to it. Name-based comparison prevents opening/leaking a
        // new handle every 250 ms when the desktop has not changed.
        HDESK SyncInputDesktop();
        HDESK m_lastKnownInputDesktop = nullptr;
        std::wstring m_lastKnownInputDesktopName;

        // Proactive (throttled) input-desktop rebind — see WinKeyboardInjector.h.
        // SendInput returns 1 even when bound to a stale desktop, so we re-bind
        // to the current input desktop at most every 250 ms before injecting.
        void      EnsureInputDesktop();
        ULONGLONG m_lastDesktopSyncMs = 0;

        // SetThreadDesktop is per thread and each session injects from its own
        // thread, so the throttle and the binding are tracked by thread id.
        DWORD     m_lastDesktopSyncThreadId = 0;
        DWORD     m_boundThreadId = 0;
    };

} // namespace nsdk::ctls::svr

#endif

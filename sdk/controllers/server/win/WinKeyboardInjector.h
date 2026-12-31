/*
 * NimbusStream SDK — Windows SendInput Keyboard Injector (Server)
 * AMD ref: controllers/server/win/KeyboardControllerWinSvr.h
 * Namespace: nsdk::ctls::svr
 *
 * Uses SendInput with KEYBDINPUT for scancode and virtual key injection.
 * Supports unicode character input via KEYEVENTF_UNICODE.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32

#include "../KeyboardControllerSvr.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <atomic>
#include <string>

namespace nsdk::ctls::svr
{
    class WinKeyboardInjector : public KeyboardController
    {
    public:
        explicit WinKeyboardInjector(ControllerManagerPtr pControllerManager);
        virtual ~WinKeyboardInjector() = default;

        // Game seat: drop the Windows keys instead of injecting them.
        void SetBlockSystemKeys(bool block) noexcept { m_blockSystemKeys.store(block); }

    protected:
        void SendKeyboardScanCode(int64_t key) override;
        void SendKeyboardCharacter(uint32_t unicodeChar) override;

    private:
        std::atomic<bool> m_blockSystemKeys{false};

        // The current thread must keep its OpenInputDesktop handle alive while
        // it is bound to it. Name-based comparison prevents opening/leaking a
        // new handle every 250 ms when the desktop has not changed.
        HDESK SyncInputDesktop();
        HDESK m_lastKnownInputDesktop = nullptr;
        std::wstring m_lastKnownInputDesktopName;

        // Proactive (throttled) input-desktop rebind. SendInput returns 1 even
        // when the injecting thread is bound to a now-inactive desktop, so the
        // on-failure retry never fires and keystrokes silently stop landing
        // after ANY desktop switch (lock/unlock, screensaver, secure desktop,
        // session reconnect) — the "keyboard works then stops" symptom. We
        // re-bind to the current input desktop at most every 250 ms before
        // injecting, which is what makes ViGEm gamepad input look "always on"
        // by comparison (it injects below the desktop layer). Cheap kernel call.
        void      EnsureInputDesktop();
        ULONGLONG m_lastDesktopSyncMs = 0;

        // SetThreadDesktop is per thread and each session injects from its own
        // thread, so the throttle and the binding are tracked by thread id.
        DWORD     m_lastDesktopSyncThreadId = 0;
        DWORD     m_boundThreadId = 0;

        // ── NimbusHid virtual-HID path ──────────────────────────────────────
        // When the NimbusHid driver is installed, keys are injected as a real
        // HID keyboard (all sessions). We maintain the current HID report state
        // (modifier byte + 6-key rollover array) and resend it on each change.
        // Falls back to SendInput when the driver is unavailable.
        bool    TryHidKey(uint16_t vk, bool isUp);
        uint8_t m_hidModifiers = 0;
        uint8_t m_hidKeys[6] = {0, 0, 0, 0, 0, 0};   // HID usage IDs, 0 = empty slot
    };

} // namespace nsdk::ctls::svr

#endif

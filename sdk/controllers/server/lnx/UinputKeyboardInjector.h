/*
 * NimbusStream SDK — Enterprise Linux uinput Keyboard Injector (Server)
 *
 * AMD ref: controllers/server/lnx/KeyboardControllerLnxSvr.h
 * GFN ref: NVIDIA GeForce NOW uinput keyboard injection
 * Linux kernel ref: Documentation/input/event-codes.rst
 * Namespace: nsdk::ctls::svr
 *
 * Professional-grade virtual keyboard via /dev/uinput:
 *   - Full 256-key support (KEY_ESC through KEY_MAX)
 *   - Windows VK → Linux keycode translation via ScancodeTable
 *   - Kernel timestamps on every event (CLOCK_MONOTONIC)
 *   - MSC_SCAN emission for applications that read scancodes
 *   - Key repeat suppression (uinput handles repeat via EV_REP)
 *   - Automatic key release on session disconnect (anti-stuck-key)
 *   - LED state synchronization (Caps Lock, Num Lock, Scroll Lock)
 *   - Non-blocking writes with EAGAIN retry
 *
 * Why uinput over XTest for keyboard:
 *   - Works with both X11 and Wayland
 *   - Proper scancode injection (XTest only supports keysyms)
 *   - Games that use raw input (SDL, libinput) see uinput events
 *   - XTest events are flagged as "synthetic" — some apps ignore them
 *   - uinput events are indistinguishable from physical keyboard
 *
 * Requires: /dev/uinput (kernel module)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#if defined(__linux__) && !defined(__ANDROID__)

#include "../KeyboardControllerSvr.h"

namespace nsdk::ctls::svr
{
    class UinputKeyboardInjector : public KeyboardController
    {
    public:
        explicit UinputKeyboardInjector(ControllerManagerPtr pControllerManager);
        virtual ~UinputKeyboardInjector();

        UinputKeyboardInjector(const UinputKeyboardInjector&) = delete;
        UinputKeyboardInjector& operator=(const UinputKeyboardInjector&) = delete;

    protected:
        void SendKeyboardScanCode(int64_t key) override;
        void SendKeyboardCharacter(uint32_t unicodeChar) override;

    private:
        bool CreateDevice();
        void DestroyDevice();

        /// Emit a single input_event with kernel timestamp.
        void EmitEvent(uint16_t type, uint16_t code, int32_t value);

        int m_fd = -1;
        bool m_deviceCreated = false;
    };

} // namespace nsdk::ctls::svr

#endif

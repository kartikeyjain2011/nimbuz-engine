/*
 * NimbusStream SDK — Enterprise Linux uinput Mouse Injector (Server)
 *
 * AMD ref: controllers/server/lnx/MouseControllerLnxSvr.h
 * GFN ref: NVIDIA GeForce NOW uses uinput for mouse injection on Linux VMs
 * Stadia ref: Google Stadia used evdev/uinput for all input injection
 * Namespace: nsdk::ctls::svr
 *
 * Professional-grade virtual mouse device via /dev/uinput:
 *   - EV_REL for relative movement (REL_X, REL_Y) — FPS games, pointer lock
 *   - EV_ABS for absolute positioning (ABS_X, ABS_Y) — UI, menus, RTS games
 *   - EV_KEY for all 5 standard mouse buttons + back/forward
 *   - REL_WHEEL + REL_WHEEL_HI_RES for smooth vertical scroll (120 units/notch)
 *   - REL_HWHEEL + REL_HWHEEL_HI_RES for horizontal scroll
 *   - Proper input_absinfo with resolution field for libinput calibration
 *   - Kernel timestamps on every event for jitter-free input processing
 *   - XQueryPointer for cursor position readback (cursor sync to client)
 *   - XFixesCursorImage for cursor bitmap capture (client-side rendering)
 *   - Batched SYN_REPORT: X+Y movement in a single report (atomic update)
 *   - Non-blocking write with error recovery
 *   - Dynamic screen resolution tracking via X11 RandR
 *
 * Why uinput over XTest:
 *   - uinput injects at the kernel input subsystem level (evdev)
 *   - Works with both X11 and Wayland compositors
 *   - Lower latency: bypasses X11 protocol overhead
 *   - Proper relative movement: XTest only supports absolute warping
 *   - High-resolution scroll: REL_WHEEL_HI_RES (120 units/notch)
 *   - Gamepad-compatible: same subsystem as physical USB devices
 *   - Used by NVIDIA GFN, Google Stadia, Xbox xCloud on Linux
 *
 * Why not libei (Input Emulation Interface):
 *   - libei is Wayland-only, not available on X11
 *   - Requires compositor support (only Mutter 45+ and KWin 6.0+)
 *   - Our VMs run X11 with NVIDIA proprietary driver (no Wayland)
 *   - uinput works universally on all Linux display servers
 *
 * Requires: /dev/uinput (kernel module), libX11, libXfixes, libXrandr
 * Link: -lX11 -lXfixes -lXrandr
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#if defined(__linux__) && !defined(__ANDROID__)

#include "../MouseControllerSvr.h"

#include <atomic>
#include <cstdint>

// Forward declarations — avoid pulling X11 headers into every translation unit
typedef struct _XDisplay Display;

namespace nsdk::ctls::svr
{
    class UinputMouseInjector : public MouseController
    {
    public:
        explicit UinputMouseInjector(ControllerManagerPtr pControllerManager);
        virtual ~UinputMouseInjector();

        UinputMouseInjector(const UinputMouseInjector&) = delete;
        UinputMouseInjector& operator=(const UinputMouseInjector&) = delete;

    protected:
        // -- MouseController pure virtual overrides --

        Size GetScreenSize() const override;
        void GetDesktopRect(Rect& rect) const override;
        bool GetMousePosition(Point& pos) const override;
        bool GetCursorInfo(CursorInfo& info) const override;
        void SendMouseInput(Float2D position, bool isAbsolute) override;
        void SendMouseButtonInput(MouseButton button, bool isDown) override;
        void SendMouseWheelInput(int64_t distance) override;
        void SendMouseHWheelInput(int64_t distance) override;

    private:
        // -- uinput device lifecycle --

        bool CreateDevice();
        void DestroyDevice();

        // -- Low-level event emission --

        /// Emit a single input_event with kernel timestamp.
        /// Uses clock_gettime(CLOCK_MONOTONIC) for accurate event timing.
        void EmitEvent(uint16_t type, uint16_t code, int32_t value);

        /// Emit EV_SYN/SYN_REPORT to flush the event batch.
        /// All events between two SYN_REPORTs are processed atomically
        /// by the kernel input subsystem — this is how X+Y relative
        /// movement arrives as a single pointer update, not two separate jumps.
        void EmitSync();

        // -- X11 display for cursor readback --

        bool OpenX11Display();
        void CloseX11Display();
        void UpdateScreenResolution();

        // -- State --

        int             m_fd = -1;              ///< /dev/uinput file descriptor
        Display*        m_display = nullptr;     ///< X11 display for cursor readback
        int             m_screen = 0;            ///< Default X11 screen number

        // Screen dimensions — updated dynamically via RandR
        std::atomic<int32_t> m_screenW{1920};
        std::atomic<int32_t> m_screenH{1080};

        // High-resolution scroll accumulator (120 units per notch)
        int32_t         m_hiResScrollAccumY = 0;
        int32_t         m_hiResScrollAccumX = 0;

        // Device creation success flag
        bool            m_deviceCreated = false;
    };

} // namespace nsdk::ctls::svr

#endif

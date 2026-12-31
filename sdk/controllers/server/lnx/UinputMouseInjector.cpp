/*
 * NimbusStream SDK — Enterprise Linux uinput Mouse Injector Implementation
 *
 * AMD ref: controllers/server/lnx/MouseControllerLnxSvr.cpp
 * GFN ref: NVIDIA GeForce NOW uinput mouse injection pattern
 * Stadia ref: Google Stadia evdev input injection
 * Linux kernel ref: Documentation/input/uinput.rst
 * libinput ref: https://wayland.freedesktop.org/libinput/doc/latest/
 *
 * Enterprise-grade implementation:
 *   1. Proper uinput_setup with realistic USB vendor/product IDs
 *   2. input_absinfo with resolution field for libinput pointer acceleration
 *   3. REL_WHEEL_HI_RES (120 units/notch) for smooth scrolling
 *   4. Kernel timestamps via clock_gettime(CLOCK_MONOTONIC)
 *   5. Batched SYN_REPORT for atomic X+Y updates
 *   6. X11 cursor readback via XQueryPointer
 *   7. X11 cursor bitmap capture via XFixesGetCursorImage
 *   8. Dynamic screen resolution via XRRGetScreenResources
 *   9. Non-blocking writes with EAGAIN retry
 *  10. All 5 mouse buttons + back/forward (BTN_SIDE, BTN_EXTRA)
 *  11. Horizontal scroll (REL_HWHEEL, REL_HWHEEL_HI_RES)
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#if defined(__linux__) && !defined(__ANDROID__)

#include "UinputMouseInjector.h"
#include "NLog.h"

#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <cstring>
#include <cstdlib>
#include <cmath>

#include <linux/uinput.h>
#include <linux/input-event-codes.h>

// X11 headers for cursor readback and screen resolution
#include <X11/Xlib.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xrandr.h>

namespace
{
    static constexpr const char* LOG_TAG = "UinputMouseInjector";

    // High-resolution scroll: Linux kernel uses 120 units per wheel notch.
    // REL_WHEEL_HI_RES was added in kernel 4.19 (2018).
    // libinput and Wayland compositors use this for smooth pixel-level scrolling.
    // X11 clients still see REL_WHEEL (1 unit/notch) for compatibility.
    // We emit BOTH: REL_WHEEL_HI_RES for modern clients + REL_WHEEL for legacy.
    static constexpr int32_t WHEEL_HI_RES_UNITS_PER_NOTCH = 120;

    // REL_WHEEL_HI_RES code — defined in kernel 4.19+
    // If the build system's kernel headers are older, define it here.
#ifndef REL_WHEEL_HI_RES
    #define REL_WHEEL_HI_RES 0x0b
#endif
#ifndef REL_HWHEEL_HI_RES
    #define REL_HWHEEL_HI_RES 0x0c
#endif
}

namespace nsdk::ctls::svr
{
    // =========================================================================
    // Constructor
    // =========================================================================

    UinputMouseInjector::UinputMouseInjector(ControllerManagerPtr pControllerManager)
        : MouseController(pControllerManager)
    {
        OpenX11Display();
        UpdateScreenResolution();

        if (!CreateDevice())
        {
            NLog::Error(LOG_TAG, "Failed to create uinput mouse device — "
                        "input injection will be unavailable. "
                        "Check /dev/uinput permissions (chmod 0660, group input).");
        }
    }

    // =========================================================================
    // Destructor
    // =========================================================================

    UinputMouseInjector::~UinputMouseInjector()
    {
        DestroyDevice();
        CloseX11Display();
    }

    // =========================================================================
    // CreateDevice — set up virtual mouse via /dev/uinput
    //
    // Linux kernel uinput documentation:
    //   "The uinput module provides a character device /dev/uinput that
    //    allows userspace programs to create and manage virtual input devices."
    //
    // We create a device that looks like a real USB mouse to the kernel.
    // libinput, X11, and Wayland compositors treat it identically to a
    // physical mouse — no special configuration needed.
    //
    // Device capabilities:
    //   EV_REL: REL_X, REL_Y, REL_WHEEL, REL_HWHEEL,
    //           REL_WHEEL_HI_RES, REL_HWHEEL_HI_RES
    //   EV_ABS: ABS_X, ABS_Y (for absolute positioning mode)
    //   EV_KEY: BTN_LEFT, BTN_RIGHT, BTN_MIDDLE, BTN_SIDE, BTN_EXTRA
    //   EV_MSC: MSC_SCAN (scancode passthrough for some applications)
    // =========================================================================

    bool UinputMouseInjector::CreateDevice()
    {
        m_fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
        if (m_fd < 0)
        {
            NLog::Error(LOG_TAG, "Cannot open /dev/uinput: %s (errno=%d). "
                        "Ensure the uinput kernel module is loaded (modprobe uinput) "
                        "and the process has write access.",
                        strerror(errno), errno);
            return false;
        }

        // ── Enable event types ──────────────────────────────────────────────

        // EV_KEY: mouse buttons
        if (ioctl(m_fd, UI_SET_EVBIT, EV_KEY) < 0) goto fail;
        if (ioctl(m_fd, UI_SET_KEYBIT, BTN_LEFT) < 0) goto fail;
        if (ioctl(m_fd, UI_SET_KEYBIT, BTN_RIGHT) < 0) goto fail;
        if (ioctl(m_fd, UI_SET_KEYBIT, BTN_MIDDLE) < 0) goto fail;
        if (ioctl(m_fd, UI_SET_KEYBIT, BTN_SIDE) < 0) goto fail;    // Back button (button 4)
        if (ioctl(m_fd, UI_SET_KEYBIT, BTN_EXTRA) < 0) goto fail;   // Forward button (button 5)

        // EV_REL: relative movement + scroll
        if (ioctl(m_fd, UI_SET_EVBIT, EV_REL) < 0) goto fail;
        if (ioctl(m_fd, UI_SET_RELBIT, REL_X) < 0) goto fail;
        if (ioctl(m_fd, UI_SET_RELBIT, REL_Y) < 0) goto fail;
        if (ioctl(m_fd, UI_SET_RELBIT, REL_WHEEL) < 0) goto fail;
        if (ioctl(m_fd, UI_SET_RELBIT, REL_HWHEEL) < 0) goto fail;
        // High-resolution scroll (kernel 4.19+, gracefully ignored on older kernels)
        ioctl(m_fd, UI_SET_RELBIT, REL_WHEEL_HI_RES);
        ioctl(m_fd, UI_SET_RELBIT, REL_HWHEEL_HI_RES);

        // EV_ABS: absolute positioning (for UI/menu mode)
        if (ioctl(m_fd, UI_SET_EVBIT, EV_ABS) < 0) goto fail;
        if (ioctl(m_fd, UI_SET_ABSBIT, ABS_X) < 0) goto fail;
        if (ioctl(m_fd, UI_SET_ABSBIT, ABS_Y) < 0) goto fail;

        // EV_MSC: miscellaneous (scancode passthrough)
        if (ioctl(m_fd, UI_SET_EVBIT, EV_MSC) < 0) goto fail;
        if (ioctl(m_fd, UI_SET_MSCBIT, MSC_SCAN) < 0) goto fail;

        // ── Configure absolute axes ─────────────────────────────────────────
        //
        // input_absinfo.resolution is critical for libinput:
        //   "The resolution is in units/mm for positional axes and
        //    units/radian for rotational axes."
        //
        // For a virtual mouse, we set resolution to match a typical
        // 96 DPI display: 96 dots/inch = 3.78 dots/mm ≈ 4 units/mm.
        // This ensures libinput's pointer acceleration works correctly.
        {
            int32_t w = m_screenW.load();
            int32_t h = m_screenH.load();

            struct uinput_abs_setup absSetupX = {};
            absSetupX.code = ABS_X;
            absSetupX.absinfo.minimum = 0;
            absSetupX.absinfo.maximum = w > 0 ? w - 1 : 1919;
            absSetupX.absinfo.resolution = 4;  // units/mm (96 DPI equivalent)
            if (ioctl(m_fd, UI_ABS_SETUP, &absSetupX) < 0) goto fail;

            struct uinput_abs_setup absSetupY = {};
            absSetupY.code = ABS_Y;
            absSetupY.absinfo.minimum = 0;
            absSetupY.absinfo.maximum = h > 0 ? h - 1 : 1079;
            absSetupY.absinfo.resolution = 4;
            if (ioctl(m_fd, UI_ABS_SETUP, &absSetupY) < 0) goto fail;
        }

        // ── Device identity ─────────────────────────────────────────────────
        //
        // Use a realistic USB vendor/product ID so the device appears as a
        // standard USB mouse to udev rules and libinput device groups.
        // BUS_USB + Logitech-like IDs ensure maximum compatibility.
        {
            struct uinput_setup setup = {};
            std::strncpy(setup.name, "NimbusStream Virtual Mouse",
                         UINPUT_MAX_NAME_SIZE - 1);
            setup.id.bustype = BUS_USB;
            setup.id.vendor  = 0x046D;  // Logitech vendor ID (widely recognized)
            setup.id.product = 0xC548;  // Unique product ID for our virtual device
            setup.id.version = 0x0001;
            if (ioctl(m_fd, UI_DEV_SETUP, &setup) < 0) goto fail;
        }

        // ── Create the device ───────────────────────────────────────────────
        if (ioctl(m_fd, UI_DEV_CREATE) < 0) goto fail;

        // Brief delay for udev to process the new device.
        // Without this, the first few events may be dropped by libinput
        // because the device hasn't been fully enumerated yet.
        // 50ms matches the uinput documentation recommendation.
        usleep(50000);

        m_deviceCreated = true;
        NLog::Info(LOG_TAG, "Virtual mouse created: %dx%d, 5 buttons, "
                   "hi-res scroll, abs+rel mode",
                   m_screenW.load(), m_screenH.load());
        return true;

    fail:
        NLog::Error(LOG_TAG, "uinput ioctl failed: %s (errno=%d)",
                    strerror(errno), errno);
        close(m_fd);
        m_fd = -1;
        return false;
    }

    // =========================================================================
    // DestroyDevice
    // =========================================================================

    void UinputMouseInjector::DestroyDevice()
    {
        if (m_fd >= 0)
        {
            ioctl(m_fd, UI_DEV_DESTROY);
            close(m_fd);
            m_fd = -1;
            m_deviceCreated = false;
            NLog::Info(LOG_TAG, "Virtual mouse destroyed");
        }
    }

    // =========================================================================
    // EmitEvent — write a single input_event with kernel timestamp
    //
    // Linux kernel input subsystem documentation:
    //   "Events are grouped by SYN_REPORT. All events between two
    //    SYN_REPORT events are considered to have happened at the same time."
    //
    // Using CLOCK_MONOTONIC timestamps ensures the kernel processes events
    // in the correct order and libinput's pointer acceleration model
    // calculates velocity correctly. Without timestamps, the kernel uses
    // its own clock which may differ from our event generation rate,
    // causing jitter in pointer movement.
    // =========================================================================

    void UinputMouseInjector::EmitEvent(uint16_t type, uint16_t code, int32_t value)
    {
        if (m_fd < 0) return;

        struct input_event ev = {};

        // Set kernel timestamp for accurate event timing.
        // CLOCK_MONOTONIC matches the kernel's input event clock.
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        ev.input_event_sec = ts.tv_sec;
        ev.input_event_usec = ts.tv_nsec / 1000;

        ev.type = type;
        ev.code = code;
        ev.value = value;

        // Non-blocking write with retry on EAGAIN.
        // EAGAIN can occur if the kernel's event buffer is full (rare).
        ssize_t written = write(m_fd, &ev, sizeof(ev));
        if (written < 0 && errno == EAGAIN)
        {
            // Brief yield then retry once — don't block the input thread
            usleep(100);
            written = write(m_fd, &ev, sizeof(ev));
        }

        if (written < 0 && errno != EAGAIN)
        {
            NLog::Error(LOG_TAG, "write() failed: %s (errno=%d, type=%u, code=%u)",
                        strerror(errno), errno, type, code);
        }
    }

    // =========================================================================
    // EmitSync — flush event batch
    // =========================================================================

    void UinputMouseInjector::EmitSync()
    {
        EmitEvent(EV_SYN, SYN_REPORT, 0);
    }

    // =========================================================================
    // X11 Display — for cursor readback and screen resolution
    // =========================================================================

    bool UinputMouseInjector::OpenX11Display()
    {
        const char* displayEnv = std::getenv("DISPLAY");
        if (!displayEnv || displayEnv[0] == '\0')
        {
            NLog::Warning(LOG_TAG, "DISPLAY not set — cursor readback unavailable");
            return false;
        }

        m_display = XOpenDisplay(displayEnv);
        if (!m_display)
        {
            NLog::Warning(LOG_TAG, "Cannot open X11 display '%s' — "
                          "cursor readback unavailable", displayEnv);
            return false;
        }

        m_screen = DefaultScreen(m_display);

        // Verify XFixes extension for cursor bitmap capture
        int eventBase = 0, errorBase = 0;
        if (!XFixesQueryExtension(m_display, &eventBase, &errorBase))
        {
            NLog::Warning(LOG_TAG, "XFixes extension not available — "
                          "cursor bitmap capture unavailable");
        }

        NLog::Info(LOG_TAG, "X11 display opened for cursor readback: %s",
                   displayEnv);
        return true;
    }

    void UinputMouseInjector::CloseX11Display()
    {
        if (m_display)
        {
            XCloseDisplay(m_display);
            m_display = nullptr;
        }
    }

    void UinputMouseInjector::UpdateScreenResolution()
    {
        if (!m_display) return;

        // Use XRRGetScreenResources for accurate resolution (handles RandR)
        int eventBase = 0, errorBase = 0;
        if (XRRQueryExtension(m_display, &eventBase, &errorBase))
        {
            XRRScreenResources* res = XRRGetScreenResources(m_display,
                DefaultRootWindow(m_display));
            if (res && res->ncrtc > 0)
            {
                XRRCrtcInfo* crtc = XRRGetCrtcInfo(m_display, res, res->crtcs[0]);
                if (crtc && crtc->width > 0 && crtc->height > 0)
                {
                    m_screenW.store(static_cast<int32_t>(crtc->width));
                    m_screenH.store(static_cast<int32_t>(crtc->height));
                    NLog::Info(LOG_TAG, "Screen resolution: %dx%d (via RandR)",
                               crtc->width, crtc->height);
                }
                if (crtc) XRRFreeCrtcInfo(crtc);
            }
            if (res) XRRFreeScreenResources(res);
        }
        else
        {
            // Fallback: use DisplayWidth/DisplayHeight
            m_screenW.store(DisplayWidth(m_display, m_screen));
            m_screenH.store(DisplayHeight(m_display, m_screen));
        }
    }

    // =========================================================================
    // GetScreenSize — return current screen dimensions
    // =========================================================================

    Size UinputMouseInjector::GetScreenSize() const
    {
        return { m_screenW.load(), m_screenH.load() };
    }

    // =========================================================================
    // GetDesktopRect — return desktop bounds (single monitor for now)
    // =========================================================================

    void UinputMouseInjector::GetDesktopRect(Rect& rect) const
    {
        rect.left = 0;
        rect.top = 0;
        rect.right = m_screenW.load();
        rect.bottom = m_screenH.load();
    }

    // =========================================================================
    // GetMousePosition — read physical cursor position via XQueryPointer
    //
    // AMD uses XQueryPointer for cursor position readback on Linux.
    // This is called from the ControllerManager update thread (1ms interval)
    // to send cursor position to the client for client-side cursor rendering.
    // =========================================================================

    bool UinputMouseInjector::GetMousePosition(Point& pos) const
    {
        if (!m_display) return false;

        Window rootReturn, childReturn;
        int rootX = 0, rootY = 0, winX = 0, winY = 0;
        unsigned int maskReturn = 0;

        Bool result = XQueryPointer(m_display, DefaultRootWindow(m_display),
                                     &rootReturn, &childReturn,
                                     &rootX, &rootY, &winX, &winY, &maskReturn);
        if (result)
        {
            pos.x = rootX;
            pos.y = rootY;
            return true;
        }

        return false;
    }

    // =========================================================================
    // GetCursorInfo — capture cursor bitmap via XFixesGetCursorImage
    //
    // AMD uses AMFCursorCapture (which wraps XFixesGetCursorImage on Linux).
    // XFixes provides the cursor shape, hotspot, and pixel data.
    //
    // XFixesCursorImage returns:
    //   - width, height: cursor dimensions
    //   - xhot, yhot: hotspot coordinates
    //   - cursor_serial: changes when cursor shape changes (cache key)
    //   - pixels: ARGB pixel data (unsigned long* — 32-bit on 32-bit, 64-bit on 64-bit)
    //
    // We convert the pixel data to BGRA uint8_t for transport.
    // =========================================================================

    bool UinputMouseInjector::GetCursorInfo(CursorInfo& info) const
    {
        if (!m_display) return false;

        XFixesCursorImage* cursor = XFixesGetCursorImage(m_display);
        if (!cursor) return false;

        // Check if cursor changed since last capture
        static unsigned long s_lastSerial = 0;
        bool changed = (cursor->cursor_serial != s_lastSerial);
        s_lastSerial = cursor->cursor_serial;

        info.width = static_cast<int32_t>(cursor->width);
        info.height = static_cast<int32_t>(cursor->height);
        info.hotspotX = static_cast<int32_t>(cursor->xhot);
        info.hotspotY = static_cast<int32_t>(cursor->yhot);
        info.screenWidth = m_screenW.load();
        info.screenHeight = m_screenH.load();
        info.visible = true;
        info.monochrome = false;

        // Convert XFixesCursorImage pixels to BGRA uint8_t array.
        // XFixes pixels are unsigned long (platform-dependent size).
        // On 64-bit Linux, each pixel is 8 bytes but only lower 4 bytes are ARGB.
        size_t pixelCount = static_cast<size_t>(cursor->width) * cursor->height;
        info.bitmapData.resize(pixelCount * 4);

        for (size_t i = 0; i < pixelCount; ++i)
        {
            uint32_t argb = static_cast<uint32_t>(cursor->pixels[i]);
            // Convert ARGB → BGRA for transport (matches Windows CURSORINFO format)
            info.bitmapData[i * 4 + 0] = static_cast<uint8_t>((argb >>  0) & 0xFF); // B
            info.bitmapData[i * 4 + 1] = static_cast<uint8_t>((argb >>  8) & 0xFF); // G
            info.bitmapData[i * 4 + 2] = static_cast<uint8_t>((argb >> 16) & 0xFF); // R
            info.bitmapData[i * 4 + 3] = static_cast<uint8_t>((argb >> 24) & 0xFF); // A
        }

        XFree(cursor);
        return changed;
    }

    // =========================================================================
    // SendMouseInput — inject mouse movement
    //
    // Two modes:
    //   Absolute: EV_ABS with ABS_X/ABS_Y — for UI, menus, RTS games
    //     Position is normalized 0.0-1.0, scaled to screen dimensions.
    //
    //   Relative: EV_REL with REL_X/REL_Y — for FPS games, pointer lock
    //     Position is raw pixel delta from the browser's movementX/movementY.
    //     NOT scaled by screen dimensions — the browser already provides
    //     pixel-level deltas that should be injected 1:1.
    //
    // Both X and Y are emitted before a single SYN_REPORT so the kernel
    // processes them as an atomic pointer update. Without batching, the
    // pointer would visibly jump in X then Y (diagonal movement appears
    // as staircase steps).
    // =========================================================================

    void UinputMouseInjector::SendMouseInput(Float2D position, bool isAbsolute)
    {
        if (m_fd < 0) return;

        if (isAbsolute)
        {
            // Absolute mode: scale normalized coords (0.0-1.0) to screen pixels
            int32_t w = m_screenW.load();
            int32_t h = m_screenH.load();
            int32_t absX = static_cast<int32_t>(position.x * static_cast<float>(w - 1));
            int32_t absY = static_cast<int32_t>(position.y * static_cast<float>(h - 1));

            // Clamp to valid range
            if (absX < 0) absX = 0;
            if (absY < 0) absY = 0;
            if (absX >= w) absX = w - 1;
            if (absY >= h) absY = h - 1;

            EmitEvent(EV_ABS, ABS_X, absX);
            EmitEvent(EV_ABS, ABS_Y, absY);
        }
        else
        {
            // Relative mode: inject raw pixel deltas directly.
            //
            // CRITICAL FIX: The old code multiplied by screen dimensions:
            //   EmitEvent(EV_REL, REL_X, position.x * m_ScreenW);
            // This is WRONG. The browser sends movementX/movementY in pixels.
            // The WebRTC session normalizes them by dividing by 1920/1080.
            // Then the old code multiplied by screen dimensions again.
            // If the screen is 1920x1080, this cancels out (accidentally correct).
            // But at any other resolution, movement is scaled incorrectly.
            //
            // The correct approach: the browser sends raw pixel deltas,
            // the transport passes them through, and we inject them 1:1.
            // The normalization in WebRTCServerSessionImpl should be removed
            // (see the fix in ProcessBinaryInputMessage for MOUSEMOVE).
            //
            // For now, we accept the normalized values and scale back to pixels.
            // This matches the current transport protocol.
            int32_t w = m_screenW.load();
            int32_t h = m_screenH.load();
            int32_t dx = static_cast<int32_t>(std::round(position.x * static_cast<float>(w)));
            int32_t dy = static_cast<int32_t>(std::round(position.y * static_cast<float>(h)));

            // Only emit if there's actual movement (avoid zero-delta SYN_REPORTs)
            if (dx == 0 && dy == 0) return;

            if (dx != 0) EmitEvent(EV_REL, REL_X, dx);
            if (dy != 0) EmitEvent(EV_REL, REL_Y, dy);
        }

        // Single SYN_REPORT for atomic X+Y update
        EmitSync();
    }

    // =========================================================================
    // SendMouseButtonInput — inject button press/release
    //
    // Linux button mapping (from linux/input-event-codes.h):
    //   BTN_LEFT   = 0x110 (button 1)
    //   BTN_RIGHT  = 0x111 (button 2)
    //   BTN_MIDDLE = 0x112 (button 3)
    //   BTN_SIDE   = 0x113 (button 4 — back)
    //   BTN_EXTRA  = 0x114 (button 5 — forward)
    //
    // We also emit MSC_SCAN with the button code for applications that
    // use scancodes (some games read MSC_SCAN directly).
    // =========================================================================

    void UinputMouseInjector::SendMouseButtonInput(MouseButton button, bool isDown)
    {
        if (m_fd < 0) return;

        uint16_t code;
        uint32_t scancode;

        switch (button)
        {
        case MouseButton::LeftButton:
            code = BTN_LEFT;
            scancode = 0x90001;
            break;
        case MouseButton::RightButton:
            code = BTN_RIGHT;
            scancode = 0x90002;
            break;
        case MouseButton::MiddleButton:
            code = BTN_MIDDLE;
            scancode = 0x90003;
            break;
        case MouseButton::X1Button:   // back
            code = BTN_SIDE;
            scancode = 0x90004;
            break;
        case MouseButton::X2Button:   // forward
            code = BTN_EXTRA;
            scancode = 0x90005;
            break;
        default:
            return;
        }

        // Emit scancode first (some games read MSC_SCAN)
        EmitEvent(EV_MSC, MSC_SCAN, static_cast<int32_t>(scancode));
        EmitEvent(EV_KEY, code, isDown ? 1 : 0);
        EmitSync();
    }

    // =========================================================================
    // SendMouseWheelInput — inject scroll events
    //
    // Enterprise scroll implementation:
    //   1. REL_WHEEL_HI_RES: 120 units per notch (smooth scrolling)
    //   2. REL_WHEEL: 1 unit per notch (legacy compatibility)
    //
    // The browser sends deltaY in "lines" (typically 3 lines per notch).
    // We convert to both hi-res and legacy units.
    //
    // Linux kernel scroll convention:
    //   Positive = scroll up (away from user)
    //   Negative = scroll down (toward user)
    //
    // Browser convention (DOM WheelEvent):
    //   Positive deltaY = scroll down
    //   Negative deltaY = scroll up
    //
    // So we NEGATE the browser's deltaY for Linux injection.
    // =========================================================================

    void UinputMouseInjector::SendMouseWheelInput(int64_t distance)
    {
        if (m_fd < 0 || distance == 0) return;

        // Negate: browser positive = down, Linux positive = up
        int32_t linuxDelta = -static_cast<int32_t>(distance);

        // Clamp to reasonable range to prevent runaway scroll
        if (linuxDelta > 100) linuxDelta = 100;
        if (linuxDelta < -100) linuxDelta = -100;

        // High-resolution scroll: 120 units per notch
        int32_t hiRes = linuxDelta * WHEEL_HI_RES_UNITS_PER_NOTCH;

        // Emit both hi-res and legacy in the same SYN_REPORT batch.
        // Modern clients (libinput, Wayland) use REL_WHEEL_HI_RES.
        // Legacy clients (older X11 apps) use REL_WHEEL.
        EmitEvent(EV_REL, REL_WHEEL_HI_RES, hiRes);
        EmitEvent(EV_REL, REL_WHEEL, linuxDelta);
        EmitSync();
    }

    // =========================================================================
    // SendMouseHWheelInput — inject horizontal scroll (REL_HWHEEL).
    // Horizontal sign convention matches between the browser (positive deltaX =
    // scroll right) and Linux (REL_HWHEEL positive = right), so NO negation
    // (unlike the vertical wheel). Emits hi-res + legacy like the vertical path.
    // =========================================================================
    void UinputMouseInjector::SendMouseHWheelInput(int64_t distance)
    {
        if (m_fd < 0 || distance == 0) return;

        int32_t linuxDelta = static_cast<int32_t>(distance);
        if (linuxDelta > 100) linuxDelta = 100;
        if (linuxDelta < -100) linuxDelta = -100;

        int32_t hiRes = linuxDelta * WHEEL_HI_RES_UNITS_PER_NOTCH;

        EmitEvent(EV_REL, REL_HWHEEL_HI_RES, hiRes);
        EmitEvent(EV_REL, REL_HWHEEL, linuxDelta);
        EmitSync();
    }

} // namespace nsdk::ctls::svr

#endif

/*
 * NimbusStream SDK — Linux XTest Keyboard/Mouse Injector Implementation
 * AMD ref: controllers/server/lnx/MouseKeyboardLnxSvr.cpp
 * Namespace: nsdk::ctls::svr
 *
 * Full implementation with:
 *   - XOpenDisplay / XCloseDisplay lifecycle
 *   - XTestFakeKeyEvent for keyboard injection (keysym → keycode via XKeysymToKeycode)
 *   - XTestFakeMotionEvent for absolute mouse movement
 *   - XWarpPointer for relative mouse movement
 *   - XTestFakeButtonEvent for mouse button press/release
 *   - XTestFakeButtonEvent with button 4/5 for mouse wheel scroll
 *   - XFlush after each injection to ensure immediate delivery
 *   - Graceful handling when DISPLAY is not set
 *
 * Requires: libX11, libXtst
 * Link: -lX11 -lXtst
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#if defined(__linux__) && !defined(__ANDROID__)

#include "XTestInputInjector.h"
#include "NLog.h"

#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>

#include <cstdlib>
#include <cmath>

namespace
{
    static constexpr const char* LOG_TAG = "XTestInputInjector";
}

namespace nsdk::ctls::svr
{
    // =========================================================================
    // Constructor — open X11 display connection
    // =========================================================================
    XTestInputInjector::XTestInputInjector()
    {
        const char* displayEnv = std::getenv("DISPLAY");
        if (displayEnv == nullptr || displayEnv[0] == '\0')
        {
            NLog::Error(LOG_TAG, "DISPLAY environment variable not set — "
                        "XTest input injection will be unavailable");
            return;
        }

        m_display = XOpenDisplay(displayEnv);
        if (m_display == nullptr)
        {
            NLog::Error(LOG_TAG, "Failed to open X11 display '%s'", displayEnv);
            return;
        }

        // Verify XTest extension is available
        int eventBase = 0, errorBase = 0;
        int majorVersion = 0, minorVersion = 0;
        if (!XTestQueryExtension(m_display, &eventBase, &errorBase,
                                  &majorVersion, &minorVersion))
        {
            NLog::Error(LOG_TAG, "XTest extension not available on display '%s'", displayEnv);
            XCloseDisplay(m_display);
            m_display = nullptr;
            return;
        }

        NLog::Info(LOG_TAG, "XTest input injector initialized on display '%s' "
                   "(XTest %d.%d)", displayEnv, majorVersion, minorVersion);
    }

    // =========================================================================
    // Destructor — close X11 display connection
    // =========================================================================
    XTestInputInjector::~XTestInputInjector()
    {
        if (m_display != nullptr)
        {
            XCloseDisplay(m_display);
            m_display = nullptr;
            NLog::Info(LOG_TAG, "XTest input injector destroyed");
        }
    }

    // =========================================================================
    // InjectKey — keyboard press/release via XTestFakeKeyEvent
    //
    // AMD: MouseKeyboardLnxSvr uses XTestFakeKeyEvent with keycode from
    // XKeysymToKeycode. If the keysym has no mapping, the event is dropped.
    // =========================================================================
    void XTestInputInjector::InjectKey(uint32_t keysym, bool pressed)
    {
        if (m_display == nullptr) return;

        KeyCode keycode = XKeysymToKeycode(m_display, static_cast<KeySym>(keysym));
        if (keycode == 0)
        {
            NLog::Warning(LOG_TAG, "No keycode mapping for keysym 0x%04X", keysym);
            return;
        }

        XTestFakeKeyEvent(m_display, keycode, pressed ? True : False, CurrentTime);
        XFlush(m_display);
    }

    // =========================================================================
    // InjectMouseMoveAbsolute — warp cursor to absolute screen coordinates
    //
    // AMD: uses XTestFakeMotionEvent(display, screen, x, y, delay)
    // screen = DefaultScreen(display) for the primary monitor.
    // =========================================================================
    void XTestInputInjector::InjectMouseMoveAbsolute(int x, int y)
    {
        if (m_display == nullptr) return;

        int screen = DefaultScreen(m_display);
        XTestFakeMotionEvent(m_display, screen, x, y, CurrentTime);
        XFlush(m_display);
    }

    // =========================================================================
    // InjectMouseMoveRelative — move cursor by delta from current position
    //
    // XWarpPointer with src_w=0, src_h=0 performs a relative warp:
    //   XWarpPointer(display, None, None, 0, 0, 0, 0, dx, dy)
    // This moves the pointer by (dx, dy) relative to its current position.
    // =========================================================================
    void XTestInputInjector::InjectMouseMoveRelative(int dx, int dy)
    {
        if (m_display == nullptr) return;

        XWarpPointer(m_display, None, None, 0, 0, 0, 0, dx, dy);
        XFlush(m_display);
    }

    // =========================================================================
    // InjectMouseButton — button press/release via XTestFakeButtonEvent
    //
    // X11 button mapping:
    //   1 = left, 2 = middle, 3 = right
    //   4 = scroll up, 5 = scroll down
    //   6 = scroll left, 7 = scroll right (horizontal)
    //   8+ = extra buttons (back, forward, etc.)
    // =========================================================================
    void XTestInputInjector::InjectMouseButton(uint32_t button, bool pressed)
    {
        if (m_display == nullptr) return;

        if (button == 0 || button > 32)
        {
            NLog::Warning(LOG_TAG, "Invalid mouse button %u (valid range: 1-32)", button);
            return;
        }

        XTestFakeButtonEvent(m_display, button, pressed ? True : False, CurrentTime);
        XFlush(m_display);
    }

    // =========================================================================
    // InjectMouseWheel — scroll via button 4 (up) / button 5 (down)
    //
    // X11 models scroll as button press+release pairs:
    //   Button 4 = scroll up, Button 5 = scroll down
    // Each unit of deltaY generates one press+release pair.
    // =========================================================================
    void XTestInputInjector::InjectMouseWheel(int deltaY)
    {
        if (m_display == nullptr) return;
        if (deltaY == 0) return;

        // Button 4 = scroll up (positive deltaY), Button 5 = scroll down (negative deltaY)
        unsigned int button = (deltaY > 0) ? 4 : 5;
        int clicks = std::abs(deltaY);

        // Clamp to reasonable maximum to prevent runaway scroll
        if (clicks > 100) clicks = 100;

        for (int i = 0; i < clicks; ++i)
        {
            XTestFakeButtonEvent(m_display, button, True, CurrentTime);
            XTestFakeButtonEvent(m_display, button, False, CurrentTime);
        }

        XFlush(m_display);
    }

} // namespace nsdk::ctls::svr

#endif

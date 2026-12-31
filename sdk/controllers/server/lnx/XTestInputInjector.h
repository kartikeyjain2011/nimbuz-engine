/*
 * NimbusStream SDK — Linux XTest Keyboard/Mouse Injector (Server)
 * AMD ref: controllers/server/lnx/MouseKeyboardLnxSvr.h
 * Namespace: nsdk::ctls::svr
 *
 * Injects keyboard, mouse movement, mouse button, and mouse wheel
 * events into the X11 server via the XTest extension. This is the
 * Linux equivalent of AMD's WinMouseInjector / WinKeyboardInjector.
 *
 * Requires: libX11, libXtst (XTest extension)
 * Link: -lX11 -lXtst
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#if defined(__linux__) && !defined(__ANDROID__)

#include <cstdint>

// Forward declarations — avoid pulling X11 headers into every TU
struct _XDisplay;
typedef struct _XDisplay Display;

namespace nsdk::ctls::svr
{
    // =========================================================================
    // XTestInputInjector — X11 keyboard/mouse injection via XTest
    //
    // Lifecycle:
    //   1. Construct → opens X11 display connection
    //   2. InjectKey / InjectMouseMove / InjectMouseButton / InjectMouseWheel
    //   3. Destruct → closes display connection
    //
    // Thread safety: NOT thread-safe. Callers must serialize access
    // (the ControllerManager update thread is single-threaded).
    // =========================================================================

    class XTestInputInjector
    {
    public:
        XTestInputInjector();
        ~XTestInputInjector();

        // Non-copyable, non-movable
        XTestInputInjector(const XTestInputInjector&) = delete;
        XTestInputInjector& operator=(const XTestInputInjector&) = delete;

        /// Returns true if the X11 display was opened successfully
        bool IsValid() const { return m_display != nullptr; }

        // ── Keyboard ─────────────────────────────────────────────────────

        /// Inject a key press or release.
        /// @param keysym  X11 KeySym (e.g. XK_a, XK_Return, XK_Shift_L)
        /// @param pressed true = key down, false = key up
        void InjectKey(uint32_t keysym, bool pressed);

        // ── Mouse movement ───────────────────────────────────────────────

        /// Inject absolute mouse movement (warp to screen coordinates).
        /// @param x  absolute X coordinate on the default screen
        /// @param y  absolute Y coordinate on the default screen
        void InjectMouseMoveAbsolute(int x, int y);

        /// Inject relative mouse movement (delta from current position).
        /// Uses XWarpPointer with src_w=0, src_h=0 for relative warp.
        /// @param dx  horizontal delta (positive = right)
        /// @param dy  vertical delta (positive = down)
        void InjectMouseMoveRelative(int dx, int dy);

        // ── Mouse buttons ────────────────────────────────────────────────

        /// Inject a mouse button press or release.
        /// @param button  X11 button number (1=left, 2=middle, 3=right, 4/5=wheel)
        /// @param pressed true = button down, false = button up
        void InjectMouseButton(uint32_t button, bool pressed);

        // ── Mouse wheel ──────────────────────────────────────────────────

        /// Inject a mouse wheel scroll event.
        /// @param deltaY  scroll amount (positive = scroll up, negative = scroll down)
        ///                Each unit generates one button 4 (up) or button 5 (down) click.
        void InjectMouseWheel(int deltaY);

    private:
        Display* m_display = nullptr;
    };

} // namespace nsdk::ctls::svr

#endif

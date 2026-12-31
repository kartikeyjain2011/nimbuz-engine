// SPDX-License-Identifier: GPL-3.0-only
// Parts of this file come from Sunshine (https://github.com/LizardByte/Sunshine),
// Copyright (c) LizardByte and the Sunshine contributors, GPL-3.0-only.
// Changed for the Nimbuz streaming engine by NimbusPlay, 2025-2026.
// This notice goes before any other licence note in this file.

/*
 * NimbusStream SDK — Windows SendInput Mouse Injector Implementation
 * AMD ref: controllers/server/win/MouseControllerWinSvr.cpp
 * Namespace: nsdk::ctls::svr
 *
 * Full implementation with:
 *   - GetDesktopRect with multi-monitor MonitorFromPoint
 *   - GetMousePosition with GetPhysicalCursorPos
 *   - GetCursorInfo for cursor bitmap capture
 *   - Virtual mouse remainder tracking for sub-pixel precision
 *   - Multi-monitor support via MonitorFromPoint + MONITORINFO
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef _WIN32

#include "WinMouseInjector.h"
#include <iostream>
#include <atomic>
#include <cmath>
#include <utility>
#include <vector>

namespace nsdk::ctls::svr
{
    namespace
    {
        bool GetDesktopName(HDESK desktop, std::wstring& name)
        {
            DWORD byteCount = 0;
            (void)GetUserObjectInformationW(desktop, UOI_NAME, nullptr, 0, &byteCount);
            if (byteCount < sizeof(wchar_t))
                return false;

            std::vector<wchar_t> buffer(byteCount / sizeof(wchar_t), L'\0');
            if (!GetUserObjectInformationW(
                    desktop, UOI_NAME, buffer.data(), byteCount, &byteCount))
            {
                return false;
            }
            name.assign(buffer.data());
            return !name.empty();
        }
    }

    // =========================================================================
    // Constructor
    // =========================================================================
    WinMouseInjector::WinMouseInjector(ControllerManagerPtr pControllerManager)
        : MouseController(pControllerManager) {}

    // =========================================================================
    // GetScreenSize — get current monitor resolution
    // AMD: checks SM_CMONITORS for multi-monitor, uses MonitorFromPoint
    // to find the monitor containing the cursor
    // =========================================================================
    Size WinMouseInjector::GetScreenSize() const
    {
        if (::GetSystemMetrics(SM_CMONITORS) > 1)
        {
            Point mousePosition = {};
            GetMousePosition(mousePosition);
            const POINT pt = { mousePosition.x, mousePosition.y };
            HMONITOR hMon = ::MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
            MONITORINFO mi = {};
            mi.cbSize = sizeof(mi);
            ::GetMonitorInfoW(hMon, &mi);
            return {mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top};
        }
        return {::GetSystemMetrics(SM_CXSCREEN), ::GetSystemMetrics(SM_CYSCREEN)};
    }

    // =========================================================================
    // GetDesktopRect — get desktop rectangle for current monitor
    // AMD: MouseControllerWin::GetDesktopRect with multi-monitor support
    // Uses MonitorFromPoint to find the monitor containing the cursor,
    // returns the monitor's work area rectangle
    // =========================================================================
    void WinMouseInjector::GetDesktopRect(Rect& rect) const
    {
        if (::GetSystemMetrics(SM_CMONITORS) > 1)
        {
            Point mousePosition = {};
            GetMousePosition(mousePosition);
            const POINT pt = { mousePosition.x, mousePosition.y };
            HMONITOR hMon = ::MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
            MONITORINFO mi = {};
            mi.cbSize = sizeof(mi);
            ::GetMonitorInfoW(hMon, &mi);
            rect.left   = mi.rcMonitor.left;
            rect.top    = mi.rcMonitor.top;
            rect.right  = mi.rcMonitor.right;
            rect.bottom = mi.rcMonitor.bottom;
        }
        else
        {
            rect.left   = 0;
            rect.top    = 0;
            rect.right  = ::GetSystemMetrics(SM_CXSCREEN);
            rect.bottom = ::GetSystemMetrics(SM_CYSCREEN);
        }
    }

    // =========================================================================
    // GetMousePosition — get physical cursor position
    // AMD: uses GetPhysicalCursorPos for DPI-aware position
    // =========================================================================
    bool WinMouseInjector::GetMousePosition(Point& pos) const
    {
        POINT ptPhys;
        if (::GetPhysicalCursorPos(&ptPhys))
        {
            pos.x = ptPhys.x;
            pos.y = ptPhys.y;
            return true;
        }
        return false;
    }

    // =========================================================================
    // GetCursorInfo — capture cursor bitmap for client-side rendering
    // AMD: uses AMFCursorCapture for cursor bitmap extraction
    // We use Windows CURSORINFO + ICONINFO for cursor shape capture
    // =========================================================================
    bool WinMouseInjector::GetCursorInfo(CursorInfo& info) const
    {
        CURSORINFO ci = {};
        ci.cbSize = sizeof(ci);
        if (!::GetCursorInfo(&ci))
        {
            info.visible = false;
            return false;
        }

        info.visible = (ci.flags & CURSOR_SHOWING) != 0;

        if (ci.hCursor == nullptr)
        {
            return false;
        }

        // Get cursor hotspot and size via ICONINFO
        ICONINFO iconInfo = {};
        if (::GetIconInfo(ci.hCursor, &iconInfo))
        {
            info.hotspotX = iconInfo.xHotspot;
            info.hotspotY = iconInfo.yHotspot;

            // Get bitmap dimensions
            if (iconInfo.hbmColor != nullptr)
            {
                BITMAP bm = {};
                if (::GetObject(iconInfo.hbmColor, sizeof(bm), &bm))
                {
                    info.width = bm.bmWidth;
                    info.height = bm.bmHeight;
                    info.monochrome = false;
                }
                ::DeleteObject(iconInfo.hbmColor);
            }
            else if (iconInfo.hbmMask != nullptr)
            {
                // Monochrome cursor — mask bitmap is double height
                BITMAP bm = {};
                if (::GetObject(iconInfo.hbmMask, sizeof(bm), &bm))
                {
                    info.width = bm.bmWidth;
                    info.height = bm.bmHeight / 2; // Mask is AND + XOR stacked
                    info.monochrome = true;
                }
            }

            if (iconInfo.hbmMask != nullptr)
                ::DeleteObject(iconInfo.hbmMask);
        }

        // Screen resolution for normalization
        Size screenSize = GetScreenSize();
        info.screenWidth = screenSize.width;
        info.screenHeight = screenSize.height;

        return true;
    }

    // =========================================================================
    // SendMouseInput — inject mouse movement via SendInput
    // AMD: handles absolute (MOUSEEVENTF_ABSOLUTE with 65535 normalization)
    // and relative (screen-size scaling with sub-pixel remainder tracking)
    // =========================================================================
    void WinMouseInjector::SendMouseInput(Float2D position, bool isAbsolute)
    {
        static constexpr float kNormalizationValue = 65535.0f;
        static constexpr float kMaxRelativeDelta = 32767.0f;

        // One NaN, or a delta too large for LONG, would stay in the sub-pixel
        // remainder below and kill all later relative motion.
        if (!std::isfinite(position.x) || !std::isfinite(position.y))
            return;
        if (!isAbsolute && (std::fabs(position.x) > kMaxRelativeDelta ||
                            std::fabs(position.y) > kMaxRelativeDelta))
            return;

        // ── Enterprise virtual-HID path (relative move only) — DISABLED ────
        // Same issue: NimbusHid driver is test-signed, SubmitMouse returns true
        // but input never reaches the desktop. Re-enable once production-signed.
        // if (!isAbsolute) { ... hid.SubmitMouse ... }

        INPUT inp = {};
        inp.type = INPUT_MOUSE;
        inp.mi.dwFlags = MOUSEEVENTF_MOVE;

        if (isAbsolute)
        {
            // FIX: Use MOUSEEVENTF_ABSOLUTE WITHOUT MOUSEEVENTF_VIRTUALDESK.
            //
            // Per Microsoft docs (learn.microsoft.com/en-us/windows/win32/api/winuser/ns-winuser-mouseinput):
            //   - MOUSEEVENTF_ABSOLUTE alone: 0..65535 maps to the PRIMARY monitor
            //   - MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK: 0..65535 maps across
            //     the ENTIRE virtual desktop (all monitors combined)
            //
            // On this VM there are TWO attached heads (DISPLAY2 + DISPLAY6). With
            // VIRTUALDESK, the normalized mouse coords spread across both monitors.
            // Since we capture DISPLAY6 (which is set PRIMARY at origin 0,0), the
            // cursor may land on DISPLAY2's portion of the virtual desktop. DWM then
            // sees no visual change on DISPLAY6, returns WAIT_TIMEOUT forever from
            // AcquireNextFrame, and the stream shows a static image.
            //
            // WITHOUT VIRTUALDESK, 0..65535 maps to the PRIMARY monitor only =
            // DISPLAY6. Every cursor move from the client lands on the captured
            // head, DWM presents a new frame (cursor moved), and AcquireNextFrame
            // returns S_OK. This is the same approach as Sunshine when there's a
            // single-stream head (Sunshine offsets coords by the capture display's
            // origin, which is (0,0) for primary — equivalent to no VIRTUALDESK).
            inp.mi.dwFlags |= MOUSEEVENTF_ABSOLUTE;
            // Win32 SendInput requires MOUSEEVENTF_ABSOLUTE coordinates to be
            // normalized to 0..65535 mapped across the primary monitor
            // (learn.microsoft.com MOUSEINPUT: "absolute coordinates between
            // 0 and 65,535"). Never trust the client to pre-clamp -- an
            // out-of-range value throws the pointer off-screen. Clamp the
            // normalized [0,1] position defensively before scaling.
            const float nx = position.x < 0.0f ? 0.0f : (position.x > 1.0f ? 1.0f : position.x);
            const float ny = position.y < 0.0f ? 0.0f : (position.y > 1.0f ? 1.0f : position.y);
            position.x = nx * kNormalizationValue;
            position.y = ny * kNormalizationValue;
        }
        else
        {
            // Relative mode: the wire delta IS already the per-event change in
            // position in pixels (browser PointerLock e.movementX / e.movementY).
            // Per Win32 MOUSEINPUT docs, MOUSEEVENTF_MOVE *without* ABSOLUTE takes
            // dx/dy as "the change in position since the last reported position"
            // (relative mickeys) -- so the delta is passed DIRECTLY.
            //
            // BUG FIX (verified 1:1 vs learn.microsoft.com mouse_event/MOUSEINPUT):
            // this previously multiplied the delta by the screen size, treating it
            // as a normalized [0,1] fraction like the absolute path. An 8px move
            // became 8*1920 = 15360 mickeys, rocketing the cursor across the screen
            // -- the "mouse not working" in pointer-lock/FPS mode. The relative
            // delta must NOT be scaled by the screen dimensions.
            //
            // Sub-pixel remainder is still accumulated because PointerLock can
            // report fractional movementX on high-DPI / smoothed devices, and
            // SendInput dx/dy are integers.
            position.x += m_virtualMouseReminder.x;
            position.y += m_virtualMouseReminder.y;
            m_virtualMouseReminder.x = position.x - static_cast<float>(static_cast<LONG>(position.x));
            m_virtualMouseReminder.y = position.y - static_cast<float>(static_cast<LONG>(position.y));
        }

        inp.mi.dx = static_cast<LONG>(position.x);
        inp.mi.dy = static_cast<LONG>(position.y);

        // Proactively bind to the current input desktop before injecting.
        EnsureInputDesktop();

        // ── Desktop-sync retry (Sunshine 1:1) ──────────────────────────────
        // Same pattern as WinKeyboardInjector: if SendInput fails, re-sync to
        // the current input desktop and retry. Ensures mouse events reach the
        // foreground app even after desktop transitions (lock/unlock, UAC, etc.).
        // Source: .sunshine-ref/src/platform/windows/input.cpp::send_input()
        UINT sent = ::SendInput(1, &inp, sizeof(inp));
        if (sent != 1)
        {
            const HDESK previousDesk = m_lastKnownInputDesktop;
            if (SyncInputDesktop() != previousDesk)
            {
                sent = ::SendInput(1, &inp, sizeof(inp)); // retry on new desktop
            }
        }

        static std::atomic<uint64_t> s_moveCount{0};
        uint64_t mn = s_moveCount.fetch_add(1);
        if (mn < 20 || (mn % 240) == 0)
        {
            std::cerr << "[WinMouseInjector] SendMouseInput #" << mn << " abs=" << (isAbsolute ? 1 : 0)
                      << " dx=" << inp.mi.dx << " dy=" << inp.mi.dy
                      << " SendInput=" << sent << " err=" << (sent ? 0u : ::GetLastError()) << "\n";
        }
    }

    // =========================================================================
    // EnsureInputDesktop — proactive throttled rebind to the current input
    // desktop (see WinKeyboardInjector). Fixes "mouse works then stops" after
    // a desktop switch where SendInput still returns 1 but lands nowhere.
    // =========================================================================
    void WinMouseInjector::EnsureInputDesktop()
    {
        const ULONGLONG now = ::GetTickCount64();
        const DWORD threadId = ::GetCurrentThreadId();
        if (threadId == m_lastDesktopSyncThreadId && now - m_lastDesktopSyncMs < 250) return;
        m_lastDesktopSyncMs = now;
        m_lastDesktopSyncThreadId = threadId;
        m_lastKnownInputDesktop = SyncInputDesktop();
    }

    // =========================================================================
    // SyncInputDesktop — Sunshine syncThreadDesktop() 1:1
    // =========================================================================
    HDESK WinMouseInjector::SyncInputDesktop()
    {
        static bool s_winStaSet = false;
        if (!s_winStaSet)
        {
            HWINSTA hWinSta = OpenWindowStationA("WinSta0", FALSE,
                WINSTA_ACCESSCLIPBOARD | WINSTA_ACCESSGLOBALATOMS |
                WINSTA_CREATEDESKTOP | WINSTA_ENUMDESKTOPS |
                WINSTA_ENUMERATE | WINSTA_READATTRIBUTES |
                WINSTA_READSCREEN | WINSTA_WRITEATTRIBUTES);
            if (hWinSta)
            {
                SetProcessWindowStation(hWinSta);
                s_winStaSet = true;
            }
        }

        HDESK hDesk = OpenInputDesktop(DF_ALLOWOTHERACCOUNTHOOK, FALSE, GENERIC_ALL);
        if (!hDesk)
        {
            std::cerr << "[WinMouseInjector] OpenInputDesktop failed: "
                      << GetLastError() << "\n";
            return m_lastKnownInputDesktop;
        }

        std::wstring desktopName;
        if (GetDesktopName(hDesk, desktopName) &&
            hDesk != m_lastKnownInputDesktop &&
            desktopName == m_lastKnownInputDesktopName)
        {
            // OpenInputDesktop returns a distinct handle for the same desktop, so
            // close only the duplicate and keep our retained handle. A thread
            // that has not been bound yet still has to be bound to it.
            CloseDesktop(hDesk);
            const DWORD threadId = ::GetCurrentThreadId();
            if (threadId != m_boundThreadId)
            {
                if (SetThreadDesktop(m_lastKnownInputDesktop))
                    m_boundThreadId = threadId;
                else
                    std::cerr << "[WinMouseInjector] SetThreadDesktop failed: "
                              << GetLastError() << "\n";
            }
            return m_lastKnownInputDesktop;
        }

        if (!SetThreadDesktop(hDesk))
        {
            std::cerr << "[WinMouseInjector] SetThreadDesktop failed: "
                      << GetLastError() << "\n";
            CloseDesktop(hDesk);
            return m_lastKnownInputDesktop;
        }

        // Keep the bound handle open. CloseDesktop is documented to fail while
        // a calling-process thread is using the desktop, which is why the old
        // close-immediately implementation leaked/retained an unchecked handle.
        HDESK previous = m_lastKnownInputDesktop;
        m_lastKnownInputDesktop = hDesk;
        m_lastKnownInputDesktopName = std::move(desktopName);
        m_boundThreadId = ::GetCurrentThreadId();
        if (previous != nullptr && previous != hDesk)
        {
            CloseDesktop(previous);
        }
        return hDesk;
    }

    // =========================================================================
    // SendMouseButtonInput — inject mouse button press/release
    // =========================================================================
    void WinMouseInjector::SendMouseButtonInput(MouseButton button, bool isDown)
    {
        // ── Enterprise virtual-HID path — DISABLED ──────────────────────────
        // Same issue as WinKeyboardInjector: the NimbusHid driver is test-signed
        // and does NOT deliver input on Secure Boot systems. SubmitMouse returns
        // true but the HID report never reaches the desktop → clicks are
        // swallowed. Re-enable once the driver is production-signed.
        // auto& hid = NimbusHidClient::Instance();
        // if (hid.IsAvailable()) { ... }

        INPUT inp = {};
        inp.type = INPUT_MOUSE;
        inp.mi.mouseData = 0;

        switch (button)
        {
        case MouseButton::LeftButton:
            inp.mi.dwFlags = isDown ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
            break;
        case MouseButton::MiddleButton:
            inp.mi.dwFlags = isDown ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP;
            break;
        case MouseButton::RightButton:
            inp.mi.dwFlags = isDown ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP;
            break;
        case MouseButton::X1Button:
            inp.mi.dwFlags = isDown ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP;
            inp.mi.mouseData = XBUTTON1;
            break;
        case MouseButton::X2Button:
            inp.mi.dwFlags = isDown ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP;
            inp.mi.mouseData = XBUTTON2;
            break;
        default:
            break;
        }
        EnsureInputDesktop();
        const UINT sent = ::SendInput(1, &inp, sizeof(inp));
        const DWORD error = (sent == 1) ? ERROR_SUCCESS : ::GetLastError();
        // Log every button edge. Pointer motion is deliberately throttled, but
        // button edges are rare and this is the definitive diagnostic for a
        // perceived left/right inversion: it records the received enum, exact
        // Win32 flag, and SendInput result at the injection boundary.
        std::cerr << "[WinMouseInjector] button=" << static_cast<int>(button)
                  << " down=" << (isDown ? 1 : 0)
                  << " flags=0x" << std::hex << inp.mi.dwFlags << std::dec
                  << " sent=" << sent << " err=" << error << "\n";
    }

    // =========================================================================
    // SendMouseWheelInput — inject mouse wheel scroll
    // =========================================================================
    void WinMouseInjector::SendMouseWheelInput(int64_t distance)
    {
        INPUT inp = {};
        inp.type = INPUT_MOUSE;
        inp.mi.mouseData = static_cast<DWORD>(distance);
        inp.mi.dwFlags = MOUSEEVENTF_WHEEL;
        EnsureInputDesktop();
        ::SendInput(1, &inp, sizeof(inp));
    }

    // =========================================================================
    // SendMouseHWheelInput — inject horizontal mouse wheel (AC Pan)
    // =========================================================================
    void WinMouseInjector::SendMouseHWheelInput(int64_t distance)
    {
        INPUT inp = {};
        inp.type = INPUT_MOUSE;
        inp.mi.mouseData = static_cast<DWORD>(distance);
        inp.mi.dwFlags = MOUSEEVENTF_HWHEEL;
        EnsureInputDesktop();
        ::SendInput(1, &inp, sizeof(inp));
    }

} // namespace nsdk::ctls::svr

#endif

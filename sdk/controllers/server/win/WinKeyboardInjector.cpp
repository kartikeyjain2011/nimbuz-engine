// SPDX-License-Identifier: GPL-3.0-only
// Parts of this file come from Sunshine (https://github.com/LizardByte/Sunshine),
// Copyright (c) LizardByte and the Sunshine contributors, GPL-3.0-only.
// Changed for the Nimbuz streaming engine by NimbusPlay, 2025-2026.
// This notice goes before any other licence note in this file.

/*
 * NimbusStream SDK — Windows SendInput Keyboard Injector Implementation
 * AMD ref: controllers/server/win/KeyboardControllerWinSvr.cpp
 * Namespace: nsdk::ctls::svr
 *
 * Full implementation with:
 *   - SendKeyboardScanCode with scancode/VK/extended key handling
 *   - SendKeyboardCharacter with full surrogate pair handling for Unicode > 0x10000
 *   - IS_HIGH_SURROGATE/IS_LOW_SURROGATE validation
 *   - 4-input sequence for surrogate pairs (high down, low down, high up, low up)
 *   - Error logging for invalid UTF-32 characters
 *   - Proper KEYEVENTF_UNICODE flag usage
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef _WIN32

#include "WinKeyboardInjector.h"
#include "WinHidKeyMap.h"
#include <cstring>
#include <iostream>
#include <atomic>
#include <utility>
#include <vector>

// Surrogate pair validation macros (AMD: IS_HIGH_SURROGATE/IS_LOW_SURROGATE)
// These are defined in <winnls.h> but we define them here for clarity
#ifndef IS_HIGH_SURROGATE
#define IS_HIGH_SURROGATE(wch) (((wch) >= 0xD800) && ((wch) <= 0xDBFF))
#endif
#ifndef IS_LOW_SURROGATE
#define IS_LOW_SURROGATE(wch)  (((wch) >= 0xDC00) && ((wch) <= 0xDFFF))
#endif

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

    // ── US-English (00000409) VK→scancode table — Sunshine 1:1 ───────────────
    // Ported verbatim from .sunshine-ref/src/platform/windows/keylayout.h
    // (platf::VK_TO_SCANCODE_MAP). GameStream/Sunshine use this as the CANONICAL
    // layout for scancode conversion. The browser normalizes KeyboardEvent codes
    // to US-English VK values, so we MUST translate them with this fixed table —
    // NOT MapVirtualKey(), which uses the SERVER's active keyboard layout and
    // produces wrong scancodes when the host layout differs (the root cause of
    // "keyboard types wrong/zero keys"). Index by (vk & 0xFF).
    static const unsigned char VK_TO_SCANCODE_MAP[256] = {
        0,0,0,70,0,0,0,0,14,15,0,0,76,28,0,0,            /* 0x00-0x0f */
        42,29,56,0,58,0,0,0,0,0,0,1,0,0,0,0,             /* 0x10-0x1f */
        57,73,81,79,71,75,72,77,80,0,0,0,84,82,83,99,    /* 0x20-0x2f */
        11,2,3,4,5,6,7,8,9,10,0,0,0,0,0,0,               /* 0x30-0x3f */
        0,30,48,46,32,18,33,34,35,23,36,37,38,50,49,24,  /* 0x40-0x4f */
        25,16,19,31,20,22,47,17,45,21,44,91,92,93,0,95,  /* 0x50-0x5f */
        82,79,80,81,75,76,77,71,72,73,55,78,0,74,83,53,  /* 0x60-0x6f */
        59,60,61,62,63,64,65,66,67,68,87,88,100,101,102,103, /* 0x70-0x7f */
        104,105,106,107,108,109,110,118,0,0,0,0,0,0,0,0, /* 0x80-0x8f */
        69,70,0,0,0,0,0,0,0,0,0,0,0,0,0,0,               /* 0x90-0x9f */
        42,54,29,29,56,56,106,105,103,104,101,102,50,32,46,48, /* 0xa0-0xaf */
        25,16,36,34,108,109,107,33,0,0,39,13,51,12,52,53, /* 0xb0-0xbf */
        41,115,126,0,0,0,0,0,0,0,0,0,0,0,0,0,            /* 0xc0-0xcf */
        0,0,0,0,0,0,0,0,0,0,0,26,43,27,40,0,             /* 0xd0-0xdf */
        0,0,86,0,0,0,0,0,0,113,92,123,0,111,90,0,        /* 0xe0-0xef */
        0,91,0,95,0,94,0,0,0,93,0,98,0,0,0,0,            /* 0xf0-0xff */
    };

    // =========================================================================
    // Constructor
    // =========================================================================
    WinKeyboardInjector::WinKeyboardInjector(ControllerManagerPtr pControllerManager)
        : KeyboardController(pControllerManager) {}

    // =========================================================================
    // SendKeyboardScanCode — inject key event via SendInput
    // AMD: KeyboardControllerWin::SendKeyboardScanCode
    // Packs VK code (low 16 bits), scancode (bits 16-23), and flags (high bits)
    // into the int64_t key parameter
    // =========================================================================
    void WinKeyboardInjector::SendKeyboardScanCode(int64_t key)
    {
        WORD       vk         = static_cast<WORD>(key & 0xFFFF);

        // Dropped before state tracking, so a blocked key is never "held" and
        // needs no release on disconnect.
        if (m_blockSystemKeys.load() && (vk == VK_LWIN || vk == VK_RWIN))
            return;

        // Track key state for modifier release on disconnect
        InsertKeyboardScanCode(key);

        WORD       scan       = static_cast<WORD>((key >> 16) & 0xFF);
        const bool isUp       = (key & static_cast<int64_t>(DEVICE_KEYBOARD_UP)) != 0;
        bool       extended   = (key & static_cast<int64_t>(DEVICE_KEYBOARD_EXTENDED)) != 0;
        const bool noScancode = (key & static_cast<int64_t>(DEVICE_KEYBOARD_NO_SCANCODE)) != 0;

        // ── Enterprise virtual-HID path (NimbusHid driver) ──────────────────
        // DISABLED: The NimbusHid virtual HID keyboard driver is test-signed and
        // does NOT reliably deliver input reports on Secure Boot systems. When
        // IsAvailable() returns true but the driver's input reports don't reach
        // the target desktop, TryHidKey returns true and SWALLOWS the key —
        // SendInput fallback never runs. This was the root cause of "only some
        // keys work" (keys with HID usages got swallowed, keys without fell
        // through to SendInput). Re-enable once the driver is production-signed
        // and validated on the live VM.
        // if (vk != 0 && TryHidKey(vk, isUp))
        // {
        //     std::cerr << "[WinKeyboardInjector] vk=" << vk << " up=" << (isUp ? 1 : 0)
        //               << " via=HID\n";
        //     return;
        // }

        // WM_KEYDOWN reports Pause as 0x45 and Num Lock as 0xE045, but the key
        // itself sends 0x45 for Num Lock (Microsoft "About Keyboard Input", scan
        // code table, note 3). Native and older browser clients forward the
        // message form. Pause needs an E1 prefix, so it goes by virtual key.
        if (vk == VK_PAUSE)
        {
            scan = 0;
            extended = false;
        }
        else if (vk == VK_NUMLOCK)
        {
            extended = false;
        }

        // ── KEYBOARD FIX — Sunshine 1:1 (keylayout.h VK_TO_SCANCODE_MAP) ──────
        // The browser/WebRTC client sends a US-English-normalized Windows VK with
        // NO hardware scancode (scancode bits = 0). Per Win32 KEYBDINPUT docs:
        // "If KEYEVENTF_SCANCODE is specified, wScan identifies the key and wVk is
        // ignored." So we must supply a correct scancode. Sunshine's keyboard_update
        // converts the normalized VK with the FIXED US-English table
        // (VK_TO_SCANCODE_MAP[modcode & 0xFF]) — NOT MapVirtualKey(), which depends
        // on the host's active keyboard layout and yields wrong/zero scancodes.
        // This was the root cause of "keyboard not working / wrong keys" over WebRTC.
        if (scan == 0 && vk != 0)
        {
            scan = static_cast<WORD>(VK_TO_SCANCODE_MAP[vk & 0xFF]);
            // VKs that occupy the 0xE0 extended range need KEYEVENTF_EXTENDEDKEY
            // (arrows, nav cluster, right Ctrl/Alt, Numpad Divide, etc.) — matches
            // Sunshine keyboard_update extended-key switch.
            switch (vk)
            {
            case VK_RCONTROL: case VK_RMENU:
            case VK_LEFT: case VK_UP: case VK_RIGHT: case VK_DOWN:
            case VK_PRIOR: case VK_NEXT: case VK_END: case VK_HOME:
            case VK_INSERT: case VK_DELETE:
            case VK_DIVIDE:
            case VK_CANCEL: case VK_APPS: case VK_LWIN: case VK_RWIN:
                extended = true; break;
            default: break;
            }
            // Browser, volume, media and launch keys are all E0-prefixed too;
            // without it VK_MEDIA_PREV_TRACK (0x10) types "q".
            if (vk >= VK_BROWSER_BACK && vk <= VK_LAUNCH_APP2)
                extended = true;
        }

        INPUT inp = {};
        inp.type = INPUT_KEYBOARD;
        inp.ki.wVk   = vk;
        inp.ki.wScan = scan;

        // Proactively bind this thread to the current input desktop BEFORE
        // injecting (throttled). Without this, keys silently stop after a
        // desktop switch even though SendInput keeps returning 1.
        EnsureInputDesktop();

        // Use scancode injection whenever we have a valid scancode (game-safe);
        // fall back to VK injection only if no scancode could be derived.
        if (!noScancode && scan != 0)
            inp.ki.dwFlags |= KEYEVENTF_SCANCODE;
        if (isUp)
            inp.ki.dwFlags |= KEYEVENTF_KEYUP;
        if (extended)
            inp.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;

        // ── Desktop-sync retry (Sunshine 1:1) ──────────────────────────────
        // Sunshine wraps every SendInput call with a desktop-sync retry: if
        // SendInput fails (returns 0), it calls syncThreadDesktop() to re-bind
        // the calling thread to the current input desktop (handles Winlogon →
        // Default transitions, UAC dimming, lock/unlock). If the desktop handle
        // changed, retry once. Without this, SendInput succeeds (returns 1) but
        // keystrokes silently land on the wrong desktop when the service-launched
        // process's thread is still bound to an old desktop.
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
        // Never log which key it was: typed passwords must not reach the log.
        if (sent != 1)
        {
            const DWORD error = ::GetLastError();
            std::cerr << "[WinKeyboardInjector] SendInput failed: " << error << "\n";
        }
    }

    // =========================================================================
    // EnsureInputDesktop — proactive throttled rebind to the current input
    // desktop. Called before every injection. SetThreadDesktop to the active
    // input desktop is idempotent/cheap; throttled to 250 ms so 60 Hz+ event
    // streams don't hammer OpenInputDesktop. This is the actual fix for
    // "keyboard works then stops": a desktop switch leaves the thread bound to
    // the old desktop while SendInput still returns 1.
    // =========================================================================
    void WinKeyboardInjector::EnsureInputDesktop()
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
    // Opens the current input desktop and binds this thread to it so that
    // subsequent SendInput calls target the correct desktop.
    // Source: .sunshine-ref/src/platform/windows/misc.cpp (syncThreadDesktop)
    // =========================================================================
    HDESK WinKeyboardInjector::SyncInputDesktop()
    {
        // Ensure we're attached to the interactive window station (WinSta0).
        // NimbusSvc launches NimbusStreamServer on winsta0\default, but the
        // thread desktop binding can go stale on desktop switches.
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
                // Don't close — process must hold handle
            }
        }

        HDESK hDesk = OpenInputDesktop(DF_ALLOWOTHERACCOUNTHOOK, FALSE, GENERIC_ALL);
        if (!hDesk)
        {
            std::cerr << "[WinKeyboardInjector] OpenInputDesktop failed: "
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
                    std::cerr << "[WinKeyboardInjector] SetThreadDesktop failed: "
                              << GetLastError() << "\n";
            }
            return m_lastKnownInputDesktop;
        }

        if (!SetThreadDesktop(hDesk))
        {
            std::cerr << "[WinKeyboardInjector] SetThreadDesktop failed: "
                      << GetLastError() << "\n";
            CloseDesktop(hDesk);
            return m_lastKnownInputDesktop;
        }

        // Microsoft documents that CloseDesktop fails while a calling-process
        // thread uses the handle. Keep the newly-bound one open and close the
        // previous handle only after this thread is no longer assigned to it.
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
    // SendKeyboardCharacter — inject Unicode character via SendInput
    // AMD: KeyboardControllerWin::SendKeyboardCharacter with full surrogate
    // pair handling for characters above U+10000
    //
    // For BMP characters (≤ 0xFFFF):
    //   Send down + up with KEYEVENTF_UNICODE
    //
    // For supplementary characters (> 0x10000):
    //   1. Check if already in surrogate pair format
    //   2. If not, convert to surrogate pair: high = 0xD800 | (code >> 10),
    //      low = 0xDC00 | (code & 0x3FF)
    //   3. Validate with IS_HIGH_SURROGATE / IS_LOW_SURROGATE
    //   4. Send 4-input sequence: high down, low down, high up, low up
    //   5. Log error for invalid UTF-32 characters
    // =========================================================================
    void WinKeyboardInjector::SendKeyboardCharacter(uint32_t unicodeChar)
    {
        if (unicodeChar > 0x10000)
        {
            // Supplementary character — needs surrogate pair
            WORD h = static_cast<WORD>((unicodeChar >> 16) & 0xFFFF);
            WORD l = static_cast<WORD>(unicodeChar & 0xFFFF);

            // AMD: if not already in surrogate pair, convert it
            if (!IS_HIGH_SURROGATE(h) && !IS_LOW_SURROGATE(l))
            {
                uint32_t code = unicodeChar - 0x10000;
                h = 0xD800 | static_cast<WORD>(code >> 10);
                l = 0xDC00 | static_cast<WORD>(code & 0x3FF);
            }

            // AMD: validate surrogate pair before sending
            if (IS_HIGH_SURROGATE(h) && IS_LOW_SURROGATE(l))
            {
                // Send 4-input sequence: high down, low down, high up, low up
                INPUT inp[4] = {};
                for (int i = 0; i < 4; ++i)
                {
                    inp[i].type = INPUT_KEYBOARD;
                    inp[i].ki.dwFlags = KEYEVENTF_UNICODE;
                }

                inp[0].ki.wScan = h;                                    // High surrogate down
                inp[1].ki.wScan = l;                                    // Low surrogate down
                inp[2].ki.wScan = h; inp[2].ki.dwFlags |= KEYEVENTF_KEYUP; // High surrogate up
                inp[3].ki.wScan = l; inp[3].ki.dwFlags |= KEYEVENTF_KEYUP; // Low surrogate up

                ::SendInput(4, inp, sizeof(INPUT));
            }
            else
            {
                // AMD: AMFTraceInfo(AMF_FACILITY, L"invalid utf32 character: 0x%x, 0x%x", h, l);
                // Invalid surrogate pair — character cannot be represented
                // This can happen with malformed UTF-32 input from the client
                OutputDebugStringW(L"WinKeyboardInjector: invalid UTF-32 surrogate pair\n");
            }
        }
        else if (unicodeChar > 0)
        {
            // BMP character — single KEYEVENTF_UNICODE input
            INPUT inp = {};
            inp.type = INPUT_KEYBOARD;
            inp.ki.wScan = static_cast<WORD>(unicodeChar);
            inp.ki.dwFlags = KEYEVENTF_UNICODE;

            // Send key down
            UINT res = ::SendInput(1, &inp, sizeof(inp));
            if (res == 0)
            {
                // AMD: would log error here
            }

            // Send key up
            inp.ki.dwFlags |= KEYEVENTF_KEYUP;
            res = ::SendInput(1, &inp, sizeof(inp));
            if (res == 0)
            {
                // AMD: would log error here
            }
        }
        // else: unicodeChar == 0, ignore null character
    }

} // namespace nsdk::ctls::svr

#endif

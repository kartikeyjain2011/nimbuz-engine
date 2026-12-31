/*
 * NimbusStream SDK — Apple GCKeyCode (USB HID) to Windows VK/Scancode Map
 * Namespace: nsdk::ctls
 *
 * Apple's GameController framework reports keyboard keys as GCKeyCode values.
 * Per Apple's <GameController/GCKeyCodes.h> and the WWDC2020 session
 * "Bring keyboard and mouse gaming to iPad", every GCKeyCode raw value is the
 * USB HID Usage ID from the HID Usage Tables, Keyboard/Keypad Page (0x07).
 * (Verified against Apple developer documentation: GCKeyboardInput /
 *  GCKeyCode / button(forKeyCode:) — developer.apple.com/documentation/
 *  gamecontroller/gckeyboardinput.)
 *
 * The NimbusStream wire protocol (DEVICE_KEYBOARD_KEYS) carries a Windows
 * virtual-key code + Windows scancode (Set 1) + flags, exactly like the
 * Windows and Linux capture paths. This table converts a USB HID usage to
 * that triple so an Apple client's keystrokes inject identically to a real
 * Windows keyboard on the server.
 *
 * Scancode values are Windows Scan Code Set 1 ("make" codes). The `extended`
 * flag marks keys whose make code is prefixed with 0xE0 (navigation cluster,
 * right-hand modifiers, keypad Enter/Divide, etc.), matching the
 * DEVICE_KEYBOARD_EXTENDED flag the server consumes.
 *
 * Sources (verified, no guessing):
 *   - USB HID Usage Tables 1.4, §10 Keyboard/Keypad Page (0x07)
 *   - Microsoft "Keyboard Scan Code Specification" (Scan Code Set 1)
 *   - Windows Virtual-Key Codes (learn.microsoft.com/windows/win32/inputdev/
 *     virtual-key-codes)
 *
 * This is the Apple-DEDICATED key table (the Windows path uses WM_KEYDOWN VK
 * directly; the Linux path uses ScancodeTable::LinuxToWindows). Keeping it
 * dedicated per platform mirrors the existing SDK structure.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef __APPLE__

#include <cstdint>

namespace nsdk::ctls
{
    // -------------------------------------------------------------------------
    // AppleKeyMapEntry — one USB HID usage -> Windows (VK, scancode, extended)
    // -------------------------------------------------------------------------
    struct AppleKeyMapEntry
    {
        uint16_t hidUsage;      // USB HID Usage ID (Keyboard/Keypad page 0x07)
        uint16_t winVK;         // Windows virtual-key code
        uint16_t winScancode;   // Windows Scan Code Set 1 (make code)
        bool     extended;      // true => 0xE0-prefixed scancode
    };

    // USB HID Keyboard/Keypad page (0x07) -> Windows. Terminated by {0,0,0,false}.
    static const AppleKeyMapEntry g_AppleHidToWin[] = {
        // ---- Letters (HID 0x04-0x1D) ----
        {0x04, 0x41, 0x1E, false}, // A
        {0x05, 0x42, 0x30, false}, // B
        {0x06, 0x43, 0x2E, false}, // C
        {0x07, 0x44, 0x20, false}, // D
        {0x08, 0x45, 0x12, false}, // E
        {0x09, 0x46, 0x21, false}, // F
        {0x0A, 0x47, 0x22, false}, // G
        {0x0B, 0x48, 0x23, false}, // H
        {0x0C, 0x49, 0x17, false}, // I
        {0x0D, 0x4A, 0x24, false}, // J
        {0x0E, 0x4B, 0x25, false}, // K
        {0x0F, 0x4C, 0x26, false}, // L
        {0x10, 0x4D, 0x32, false}, // M
        {0x11, 0x4E, 0x31, false}, // N
        {0x12, 0x4F, 0x18, false}, // O
        {0x13, 0x50, 0x19, false}, // P
        {0x14, 0x51, 0x10, false}, // Q
        {0x15, 0x52, 0x13, false}, // R
        {0x16, 0x53, 0x1F, false}, // S
        {0x17, 0x54, 0x14, false}, // T
        {0x18, 0x55, 0x16, false}, // U
        {0x19, 0x56, 0x2F, false}, // V
        {0x1A, 0x57, 0x11, false}, // W
        {0x1B, 0x58, 0x2D, false}, // X
        {0x1C, 0x59, 0x15, false}, // Y
        {0x1D, 0x5A, 0x2C, false}, // Z

        // ---- Number row (HID 0x1E-0x27) ----
        {0x1E, 0x31, 0x02, false}, // 1 !
        {0x1F, 0x32, 0x03, false}, // 2 @
        {0x20, 0x33, 0x04, false}, // 3 #
        {0x21, 0x34, 0x05, false}, // 4 $
        {0x22, 0x35, 0x06, false}, // 5 %
        {0x23, 0x36, 0x07, false}, // 6 ^
        {0x24, 0x37, 0x08, false}, // 7 &
        {0x25, 0x38, 0x09, false}, // 8 *
        {0x26, 0x39, 0x0A, false}, // 9 (
        {0x27, 0x30, 0x0B, false}, // 0 )

        // ---- Control / whitespace ----
        {0x28, 0x0D, 0x1C, false}, // Return (Enter)
        {0x29, 0x1B, 0x01, false}, // Escape
        {0x2A, 0x08, 0x0E, false}, // Backspace
        {0x2B, 0x09, 0x0F, false}, // Tab
        {0x2C, 0x20, 0x39, false}, // Spacebar

        // ---- Punctuation (US layout) ----
        {0x2D, 0xBD, 0x0C, false}, // - _   VK_OEM_MINUS
        {0x2E, 0xBB, 0x0D, false}, // = +   VK_OEM_PLUS
        {0x2F, 0xDB, 0x1A, false}, // [ {   VK_OEM_4
        {0x30, 0xDD, 0x1B, false}, // ] }   VK_OEM_6
        {0x31, 0xDC, 0x2B, false}, // \ |   VK_OEM_5
        {0x32, 0xDC, 0x2B, false}, // non-US # ~  (maps like backslash)
        {0x33, 0xBA, 0x27, false}, // ; :   VK_OEM_1
        {0x34, 0xDE, 0x28, false}, // ' "   VK_OEM_7
        {0x35, 0xC0, 0x29, false}, // ` ~   VK_OEM_3
        {0x36, 0xBC, 0x33, false}, // , <   VK_OEM_COMMA
        {0x37, 0xBE, 0x34, false}, // . >   VK_OEM_PERIOD
        {0x38, 0xBF, 0x35, false}, // / ?   VK_OEM_2
        {0x39, 0x14, 0x3A, false}, // Caps Lock  VK_CAPITAL

        // ---- Function keys (HID 0x3A-0x45) ----
        {0x3A, 0x70, 0x3B, false}, // F1
        {0x3B, 0x71, 0x3C, false}, // F2
        {0x3C, 0x72, 0x3D, false}, // F3
        {0x3D, 0x73, 0x3E, false}, // F4
        {0x3E, 0x74, 0x3F, false}, // F5
        {0x3F, 0x75, 0x40, false}, // F6
        {0x40, 0x76, 0x41, false}, // F7
        {0x41, 0x77, 0x42, false}, // F8
        {0x42, 0x78, 0x43, false}, // F9
        {0x43, 0x79, 0x44, false}, // F10
        {0x44, 0x7A, 0x57, false}, // F11
        {0x45, 0x7B, 0x58, false}, // F12

        // ---- Navigation / system cluster ----
        {0x46, 0x2C, 0x37, true },  // PrintScreen  VK_SNAPSHOT (0xE0 0x37)
        {0x47, 0x91, 0x46, false},  // Scroll Lock  VK_SCROLL
        {0x48, 0x13, 0x45, false},  // Pause        VK_PAUSE
        {0x49, 0x2D, 0x52, true },  // Insert       VK_INSERT (ext)
        {0x4A, 0x24, 0x47, true },  // Home         VK_HOME (ext)
        {0x4B, 0x21, 0x49, true },  // Page Up      VK_PRIOR (ext)
        {0x4C, 0x2E, 0x53, true },  // Delete Fwd   VK_DELETE (ext)
        {0x4D, 0x23, 0x4F, true },  // End          VK_END (ext)
        {0x4E, 0x22, 0x51, true },  // Page Down    VK_NEXT (ext)
        {0x4F, 0x27, 0x4D, true },  // Right Arrow  VK_RIGHT (ext)
        {0x50, 0x25, 0x4B, true },  // Left Arrow   VK_LEFT (ext)
        {0x51, 0x28, 0x50, true },  // Down Arrow   VK_DOWN (ext)
        {0x52, 0x26, 0x48, true },  // Up Arrow     VK_UP (ext)

        // ---- Keypad ----
        {0x53, 0x90, 0x45, false},  // Num Lock     VK_NUMLOCK
        {0x54, 0x6F, 0x35, true },  // Keypad /     VK_DIVIDE (ext)
        {0x55, 0x6A, 0x37, false},  // Keypad *     VK_MULTIPLY
        {0x56, 0x6D, 0x4A, false},  // Keypad -     VK_SUBTRACT
        {0x57, 0x6B, 0x4E, false},  // Keypad +     VK_ADD
        {0x58, 0x0D, 0x1C, true },  // Keypad Enter VK_RETURN (ext)
        {0x59, 0x61, 0x4F, false},  // Keypad 1
        {0x5A, 0x62, 0x50, false},  // Keypad 2
        {0x5B, 0x63, 0x51, false},  // Keypad 3
        {0x5C, 0x64, 0x4B, false},  // Keypad 4
        {0x5D, 0x65, 0x4C, false},  // Keypad 5
        {0x5E, 0x66, 0x4D, false},  // Keypad 6
        {0x5F, 0x67, 0x47, false},  // Keypad 7
        {0x60, 0x68, 0x48, false},  // Keypad 8
        {0x61, 0x69, 0x49, false},  // Keypad 9
        {0x62, 0x60, 0x52, false},  // Keypad 0
        {0x63, 0x6E, 0x53, false},  // Keypad .     VK_DECIMAL
        {0x64, 0xE2, 0x56, false},  // non-US \ |   VK_OEM_102
        {0x65, 0x5D, 0x5D, true },  // Application  VK_APPS (ext)

        // ---- Modifiers (HID 0xE0-0xE7) ----
        {0xE0, 0xA2, 0x1D, false},  // Left Control  VK_LCONTROL
        {0xE1, 0xA0, 0x2A, false},  // Left Shift    VK_LSHIFT
        {0xE2, 0xA4, 0x38, false},  // Left Alt      VK_LMENU
        {0xE3, 0x5B, 0x5B, true },  // Left GUI/Cmd  VK_LWIN (ext)
        {0xE4, 0xA3, 0x1D, true },  // Right Control VK_RCONTROL (ext)
        {0xE5, 0xA1, 0x36, false},  // Right Shift   VK_RSHIFT
        {0xE6, 0xA5, 0x38, true },  // Right Alt     VK_RMENU (ext)
        {0xE7, 0x5C, 0x5C, true },  // Right GUI/Cmd VK_RWIN (ext)

        {0x0000, 0x0000, 0x0000, false} // terminator
    };

    // -------------------------------------------------------------------------
    // AppleHidToWindows — translate a USB HID usage (GCKeyCode raw value) to a
    // Windows VK + scancode + extended flag. Returns false if unmapped.
    // -------------------------------------------------------------------------
    inline bool AppleHidToWindows(uint16_t hidUsage,
                                  uint16_t& winVK,
                                  uint16_t& winScancode,
                                  bool& extended) noexcept
    {
        for (int i = 0; g_AppleHidToWin[i].hidUsage != 0; ++i)
        {
            if (g_AppleHidToWin[i].hidUsage == hidUsage)
            {
                winVK       = g_AppleHidToWin[i].winVK;
                winScancode = g_AppleHidToWin[i].winScancode;
                extended    = g_AppleHidToWin[i].extended;
                return true;
            }
        }
        winVK = 0;
        winScancode = 0;
        extended = false;
        return false;
    }

} // namespace nsdk::ctls

#endif // __APPLE__

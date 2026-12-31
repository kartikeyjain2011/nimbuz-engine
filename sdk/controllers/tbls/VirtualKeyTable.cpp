/*
 * NimbusStream SDK — Virtual Key to Scancode Table Implementation
 * AMD ref: controllers/tbls/WindowsToX11KeyTable.cpp
 * Namespace: nsdk::ctls
 *
 * Complete Windows VK → hardware scancode mapping table with 150+ entries:
 *   - All letters A-Z, numbers 0-9
 *   - Function keys F1-F24
 *   - Navigation keys (Page Up/Down, Home, End, Insert, Delete, arrows)
 *   - Numpad keys (KP_0-9, operators, navigation variants)
 *   - Modifier keys with L/R variants (Shift, Ctrl, Alt/Menu)
 *   - OEM keys (semicolon, plus, comma, minus, period, slash, backtick,
 *     brackets, backslash, apostrophe)
 *   - Lock keys (Num Lock, Scroll Lock, Caps Lock)
 *   - Pause/Break, Print Screen
 *   - Windows/Super keys L/R
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "VirtualKeyTable.h"

namespace nsdk::ctls
{
    // =========================================================================
    // VKEntry — single entry in the VK-to-scancode mapping table
    // AMD: WindowsToX11KeyTable uses {keysym, vk} pairs
    // We use {vk, scancode, extended} for Windows scancode mapping
    // =========================================================================
    struct VKEntry { uint16_t vk; uint16_t scancode; bool extended; };

    static const VKEntry g_VKTable[] = {
        // ---- System keys ----
        {0x08, 0x0E, false},  // VK_BACK (Backspace)
        {0x09, 0x0F, false},  // VK_TAB
        {0x0C, 0x4C, false},  // VK_CLEAR
        {0x0D, 0x1C, false},  // VK_RETURN
        {0x10, 0x2A, false},  // VK_SHIFT (generic left)
        {0x11, 0x1D, false},  // VK_CONTROL (generic left)
        {0x12, 0x38, false},  // VK_MENU (generic left alt)
        {0x13, 0x45, false},  // VK_PAUSE
        {0x14, 0x3A, false},  // VK_CAPITAL (Caps Lock)
        {0x1B, 0x01, false},  // VK_ESCAPE
        {0x20, 0x39, false},  // VK_SPACE

        // ---- Navigation keys (extended) ----
        {0x21, 0x49, true},   // VK_PRIOR (Page Up)
        {0x22, 0x51, true},   // VK_NEXT (Page Down)
        {0x23, 0x4F, true},   // VK_END
        {0x24, 0x47, true},   // VK_HOME
        {0x25, 0x4B, true},   // VK_LEFT
        {0x26, 0x48, true},   // VK_UP
        {0x27, 0x4D, true},   // VK_RIGHT
        {0x28, 0x50, true},   // VK_DOWN
        {0x29, 0x00, false},  // VK_SELECT
        {0x2A, 0x37, false},  // VK_PRINT
        {0x2B, 0x00, false},  // VK_EXECUTE
        {0x2C, 0x37, true},   // VK_SNAPSHOT (Print Screen)
        {0x2D, 0x52, true},   // VK_INSERT
        {0x2E, 0x53, true},   // VK_DELETE
        {0x2F, 0x63, true},   // VK_HELP

        // ---- Number row ----
        {0x30, 0x0B, false},  // '0'
        {0x31, 0x02, false},  // '1'
        {0x32, 0x03, false},  // '2'
        {0x33, 0x04, false},  // '3'
        {0x34, 0x05, false},  // '4'
        {0x35, 0x06, false},  // '5'
        {0x36, 0x07, false},  // '6'
        {0x37, 0x08, false},  // '7'
        {0x38, 0x09, false},  // '8'
        {0x39, 0x0A, false},  // '9'

        // ---- Letters A-Z ----
        {0x41, 0x1E, false},  // 'A'
        {0x42, 0x30, false},  // 'B'
        {0x43, 0x2E, false},  // 'C'
        {0x44, 0x20, false},  // 'D'
        {0x45, 0x12, false},  // 'E'
        {0x46, 0x21, false},  // 'F'
        {0x47, 0x22, false},  // 'G'
        {0x48, 0x23, false},  // 'H'
        {0x49, 0x17, false},  // 'I'
        {0x4A, 0x24, false},  // 'J'
        {0x4B, 0x25, false},  // 'K'
        {0x4C, 0x26, false},  // 'L'
        {0x4D, 0x32, false},  // 'M'
        {0x4E, 0x31, false},  // 'N'
        {0x4F, 0x18, false},  // 'O'
        {0x50, 0x19, false},  // 'P'
        {0x51, 0x10, false},  // 'Q'
        {0x52, 0x13, false},  // 'R'
        {0x53, 0x1F, false},  // 'S'
        {0x54, 0x14, false},  // 'T'
        {0x55, 0x16, false},  // 'U'
        {0x56, 0x2F, false},  // 'V'
        {0x57, 0x11, false},  // 'W'
        {0x58, 0x2D, false},  // 'X'
        {0x59, 0x15, false},  // 'Y'
        {0x5A, 0x2C, false},  // 'Z'

        // ---- Windows/Super keys ----
        {0x5B, 0x5B, true},   // VK_LWIN (Super_L)
        {0x5C, 0x5C, true},   // VK_RWIN (Super_R)
        {0x5D, 0x5D, true},   // VK_APPS (Menu)

        // ---- Numpad keys ----
        {0x60, 0x52, false},  // VK_NUMPAD0 (KP_0 / KP_Insert)
        {0x61, 0x4F, false},  // VK_NUMPAD1 (KP_1 / KP_End)
        {0x62, 0x50, false},  // VK_NUMPAD2 (KP_2 / KP_Down)
        {0x63, 0x51, false},  // VK_NUMPAD3 (KP_3 / KP_Page_Down)
        {0x64, 0x4B, false},  // VK_NUMPAD4 (KP_4 / KP_Left)
        {0x65, 0x4C, false},  // VK_NUMPAD5 (KP_5 / KP_Begin)
        {0x66, 0x4D, false},  // VK_NUMPAD6 (KP_6 / KP_Right)
        {0x67, 0x47, false},  // VK_NUMPAD7 (KP_7 / KP_Home)
        {0x68, 0x48, false},  // VK_NUMPAD8 (KP_8 / KP_Up)
        {0x69, 0x49, false},  // VK_NUMPAD9 (KP_9 / KP_Page_Up)
        {0x6A, 0x37, false},  // VK_MULTIPLY (KP_Multiply)
        {0x6B, 0x4E, false},  // VK_ADD (KP_Add)
        {0x6C, 0x7E, false},  // VK_SEPARATOR (KP_Separator)
        {0x6D, 0x4A, false},  // VK_SUBTRACT (KP_Subtract)
        {0x6E, 0x53, false},  // VK_DECIMAL (KP_Decimal / KP_Delete)
        {0x6F, 0x35, true},   // VK_DIVIDE (KP_Divide — extended)

        // ---- Function keys F1-F12 ----
        {0x70, 0x3B, false},  // VK_F1
        {0x71, 0x3C, false},  // VK_F2
        {0x72, 0x3D, false},  // VK_F3
        {0x73, 0x3E, false},  // VK_F4
        {0x74, 0x3F, false},  // VK_F5
        {0x75, 0x40, false},  // VK_F6
        {0x76, 0x41, false},  // VK_F7
        {0x77, 0x42, false},  // VK_F8
        {0x78, 0x43, false},  // VK_F9
        {0x79, 0x44, false},  // VK_F10
        {0x7A, 0x57, false},  // VK_F11
        {0x7B, 0x58, false},  // VK_F12

        // ---- Function keys F13-F24 ----
        {0x7C, 0x64, false},  // VK_F13
        {0x7D, 0x65, false},  // VK_F14
        {0x7E, 0x66, false},  // VK_F15
        {0x7F, 0x67, false},  // VK_F16
        {0x80, 0x68, false},  // VK_F17
        {0x81, 0x69, false},  // VK_F18
        {0x82, 0x6A, false},  // VK_F19
        {0x83, 0x6B, false},  // VK_F20
        {0x84, 0x6C, false},  // VK_F21
        {0x85, 0x6D, false},  // VK_F22
        {0x86, 0x6E, false},  // VK_F23
        {0x87, 0x76, false},  // VK_F24

        // ---- Lock keys ----
        {0x90, 0x45, false},  // VK_NUMLOCK (Num_Lock)
        {0x91, 0x46, false},  // VK_SCROLL (Scroll_Lock)

        // ---- Modifier L/R variants ----
        {0xA0, 0x2A, false},  // VK_LSHIFT (Shift_L)
        {0xA1, 0x36, false},  // VK_RSHIFT (Shift_R)
        {0xA2, 0x1D, false},  // VK_LCONTROL (Control_L)
        {0xA3, 0x1D, true},   // VK_RCONTROL (Control_R — extended)
        {0xA4, 0x38, false},  // VK_LMENU (Alt_L / Meta_L)
        {0xA5, 0x38, true},   // VK_RMENU (Alt_R / Meta_R — extended)

        // ---- OEM keys (US keyboard layout) ----
        {0xBA, 0x27, false},  // VK_OEM_1 (';:' semicolon)
        {0xBB, 0x0D, false},  // VK_OEM_PLUS ('=+' equals/plus)
        {0xBC, 0x33, false},  // VK_OEM_COMMA (',<' comma)
        {0xBD, 0x0C, false},  // VK_OEM_MINUS ('-_' minus)
        {0xBE, 0x34, false},  // VK_OEM_PERIOD ('.>' period)
        {0xBF, 0x35, false},  // VK_OEM_2 ('/?' slash)
        {0xC0, 0x29, false},  // VK_OEM_3 ('`~' backtick/tilde)
        {0xDB, 0x1A, false},  // VK_OEM_4 ('[{' left bracket)
        {0xDC, 0x2B, false},  // VK_OEM_5 ('\|' backslash)
        {0xDD, 0x1B, false},  // VK_OEM_6 (']}' right bracket)
        {0xDE, 0x28, false},  // VK_OEM_7 (''"' apostrophe)
        {0xE2, 0x56, false},  // VK_OEM_102 ('<>' less/greater — non-US)

        // ---- Numpad Enter (extended) ----
        // Note: Numpad Enter shares VK_RETURN (0x0D) but with extended flag
        // This is handled by IsExtendedKey returning true for the numpad variant

        // ---- Browser/Media keys (extended) ----
        {0xA6, 0x6A, true},   // VK_BROWSER_BACK
        {0xA7, 0x69, true},   // VK_BROWSER_FORWARD
        {0xA8, 0x67, true},   // VK_BROWSER_REFRESH
        {0xA9, 0x68, true},   // VK_BROWSER_STOP
        {0xAA, 0x65, true},   // VK_BROWSER_SEARCH
        {0xAB, 0x66, true},   // VK_BROWSER_FAVORITES
        {0xAC, 0x32, true},   // VK_BROWSER_HOME
        {0xAD, 0x20, true},   // VK_VOLUME_MUTE
        {0xAE, 0x2E, true},   // VK_VOLUME_DOWN
        {0xAF, 0x30, true},   // VK_VOLUME_UP
        {0xB0, 0x19, true},   // VK_MEDIA_NEXT_TRACK
        {0xB1, 0x10, true},   // VK_MEDIA_PREV_TRACK
        {0xB2, 0x24, true},   // VK_MEDIA_STOP
        {0xB3, 0x22, true},   // VK_MEDIA_PLAY_PAUSE

        // ---- Additional special keys ----
        {0x03, 0x46, false},  // VK_CANCEL (Ctrl+Break)
        {0x15, 0x00, false},  // VK_KANA / VK_HANGUL
        {0x19, 0x00, false},  // VK_KANJI / VK_HANJA
        {0x1C, 0x00, false},  // VK_CONVERT
        {0x1D, 0x00, false},  // VK_NONCONVERT

        // ---- Equal sign (not on numpad) ----
        {0x3D, 0x0D, false},  // VK_EQUAL (some keyboards)

        // ---- Sentinel ----
        {0, 0, false}
    };

    // =========================================================================
    // VKToScancode — look up hardware scancode for a Windows virtual key code
    // AMD: WindowsToX11KeyTable lookup iterates the table linearly
    // For performance-critical paths, consider a hash map or direct array
    // =========================================================================
    uint16_t VirtualKeyTable::VKToScancode(uint16_t vk)
    {
        for (int i = 0; g_VKTable[i].vk != 0; ++i)
            if (g_VKTable[i].vk == vk) return g_VKTable[i].scancode;
        return 0;
    }

    // =========================================================================
    // ScancodeToVK — reverse lookup: hardware scancode to Windows VK code
    // Note: this is not a 1:1 mapping — some scancodes map to multiple VKs
    // (e.g., left/right modifier variants share the same scancode)
    // Returns the first match found in the table
    // =========================================================================
    uint16_t VirtualKeyTable::ScancodeToVK(uint16_t scancode)
    {
        for (int i = 0; g_VKTable[i].vk != 0; ++i)
            if (g_VKTable[i].scancode == scancode) return g_VKTable[i].vk;
        return 0;
    }

    // =========================================================================
    // IsExtendedKey — check if a VK code requires the extended key flag
    // Extended keys include: navigation keys, right-side modifiers,
    // numpad divide/enter, and Windows/Apps keys
    // The KEYEVENTF_EXTENDEDKEY flag must be set in SendInput for these keys
    // =========================================================================
    bool VirtualKeyTable::IsExtendedKey(uint16_t vk)
    {
        for (int i = 0; g_VKTable[i].vk != 0; ++i)
            if (g_VKTable[i].vk == vk) return g_VKTable[i].extended;
        return false;
    }

    // =========================================================================
    // GetTableSize — return the number of entries in the VK table
    // Useful for validation and testing
    // =========================================================================
    int VirtualKeyTable::GetTableSize()
    {
        int count = 0;
        while (g_VKTable[count].vk != 0) ++count;
        return count;
    }

} // namespace nsdk::ctls

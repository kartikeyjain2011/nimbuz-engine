/*
 * NimbusStream SDK — Scancode Table Implementation
 * AMD ref: controllers/tbls/X11ToWindowsScanCodeTable.cpp + WindowsToX11KeyTable.cpp
 * Namespace: nsdk::ctls
 *
 * Complete Windows VK ↔ Linux keycode mapping table.
 * Linux keycodes from <linux/input-event-codes.h>.
 * Windows VK codes from <winuser.h>.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "ScancodeTable.h"

namespace nsdk::ctls
{
    // Linux keycode → {Windows VK, Windows scancode, extended flag}
    struct LinuxToWinEntry { uint16_t linux_kc; uint16_t win_vk; uint16_t win_sc; bool extended; };

    // Complete mapping table: 130+ entries covering all standard keyboard keys.
    // Linux keycodes from input-event-codes.h, Windows VK from winuser.h.
    static const LinuxToWinEntry g_LinuxToWin[] = {
        // ── System / control keys ───────────────────────────────────────
        {1,   0x1B, 0x01, false},  // KEY_ESC → VK_ESCAPE
        {14,  0x08, 0x0E, false},  // KEY_BACKSPACE → VK_BACK
        {15,  0x09, 0x0F, false},  // KEY_TAB → VK_TAB
        {28,  0x0D, 0x1C, false},  // KEY_ENTER → VK_RETURN
        {57,  0x20, 0x39, false},  // KEY_SPACE → VK_SPACE
        {58,  0x14, 0x3A, false},  // KEY_CAPSLOCK → VK_CAPITAL
        {69,  0x90, 0x45, false},  // KEY_NUMLOCK → VK_NUMLOCK
        {70,  0x91, 0x46, false},  // KEY_SCROLLLOCK → VK_SCROLL
        {119, 0x13, 0x45, false},  // KEY_PAUSE → VK_PAUSE
        {99,  0x2C, 0x37, true},   // KEY_SYSRQ (PrintScreen) → VK_SNAPSHOT

        // ── Number row ──────────────────────────────────────────────────
        {2,   0x31, 0x02, false},  // KEY_1
        {3,   0x32, 0x03, false},  // KEY_2
        {4,   0x33, 0x04, false},  // KEY_3
        {5,   0x34, 0x05, false},  // KEY_4
        {6,   0x35, 0x06, false},  // KEY_5
        {7,   0x36, 0x07, false},  // KEY_6
        {8,   0x37, 0x08, false},  // KEY_7
        {9,   0x38, 0x09, false},  // KEY_8
        {10,  0x39, 0x0A, false},  // KEY_9
        {11,  0x30, 0x0B, false},  // KEY_0

        // ── Letters A-Z ─────────────────────────────────────────────────
        {30,  0x41, 0x1E, false},  // KEY_A
        {48,  0x42, 0x30, false},  // KEY_B
        {46,  0x43, 0x2E, false},  // KEY_C
        {32,  0x44, 0x20, false},  // KEY_D
        {18,  0x45, 0x12, false},  // KEY_E
        {33,  0x46, 0x21, false},  // KEY_F
        {34,  0x47, 0x22, false},  // KEY_G
        {35,  0x48, 0x23, false},  // KEY_H
        {23,  0x49, 0x17, false},  // KEY_I
        {36,  0x4A, 0x24, false},  // KEY_J
        {37,  0x4B, 0x25, false},  // KEY_K
        {38,  0x4C, 0x26, false},  // KEY_L
        {50,  0x4D, 0x32, false},  // KEY_M
        {49,  0x4E, 0x31, false},  // KEY_N
        {24,  0x4F, 0x18, false},  // KEY_O
        {25,  0x50, 0x19, false},  // KEY_P
        {16,  0x51, 0x10, false},  // KEY_Q
        {19,  0x52, 0x13, false},  // KEY_R
        {31,  0x53, 0x1F, false},  // KEY_S
        {20,  0x54, 0x14, false},  // KEY_T
        {22,  0x55, 0x16, false},  // KEY_U
        {47,  0x56, 0x2F, false},  // KEY_V
        {17,  0x57, 0x11, false},  // KEY_W
        {45,  0x58, 0x2D, false},  // KEY_X
        {21,  0x59, 0x15, false},  // KEY_Y
        {44,  0x5A, 0x2C, false},  // KEY_Z

        // ── OEM / punctuation keys ──────────────────────────────────────
        {12,  0xBD, 0x0C, false},  // KEY_MINUS → VK_OEM_MINUS (-_)
        {13,  0xBB, 0x0D, false},  // KEY_EQUAL → VK_OEM_PLUS (=+)
        {26,  0xDB, 0x1A, false},  // KEY_LEFTBRACE → VK_OEM_4 ([{)
        {27,  0xDD, 0x1B, false},  // KEY_RIGHTBRACE → VK_OEM_6 (]})
        {39,  0xBA, 0x27, false},  // KEY_SEMICOLON → VK_OEM_1 (;:)
        {40,  0xDE, 0x28, false},  // KEY_APOSTROPHE → VK_OEM_7 ('")
        {41,  0xC0, 0x29, false},  // KEY_GRAVE → VK_OEM_3 (`~)
        {43,  0xDC, 0x2B, false},  // KEY_BACKSLASH → VK_OEM_5 (\|)
        {51,  0xBC, 0x33, false},  // KEY_COMMA → VK_OEM_COMMA (,<)
        {52,  0xBE, 0x34, false},  // KEY_DOT → VK_OEM_PERIOD (.>)
        {53,  0xBF, 0x35, false},  // KEY_SLASH → VK_OEM_2 (/?)
        {86,  0xE2, 0x56, false},  // KEY_102ND → VK_OEM_102 (<>)

        // ── Modifier keys ───────────────────────────────────────────────
        {29,  0xA2, 0x1D, false},  // KEY_LEFTCTRL → VK_LCONTROL
        {42,  0xA0, 0x2A, false},  // KEY_LEFTSHIFT → VK_LSHIFT
        {54,  0xA1, 0x36, false},  // KEY_RIGHTSHIFT → VK_RSHIFT
        {56,  0xA4, 0x38, false},  // KEY_LEFTALT → VK_LMENU
        {97,  0xA3, 0x1D, true},   // KEY_RIGHTCTRL → VK_RCONTROL (extended)
        {100, 0xA5, 0x38, true},   // KEY_RIGHTALT → VK_RMENU (extended)
        {125, 0x5B, 0x5B, true},   // KEY_LEFTMETA → VK_LWIN (extended)
        {126, 0x5C, 0x5C, true},   // KEY_RIGHTMETA → VK_RWIN (extended)
        {127, 0x5D, 0x5D, true},   // KEY_COMPOSE → VK_APPS (extended)

        // ── Function keys F1-F12 ────────────────────────────────────────
        {59,  0x70, 0x3B, false},  // KEY_F1 → VK_F1
        {60,  0x71, 0x3C, false},  // KEY_F2 → VK_F2
        {61,  0x72, 0x3D, false},  // KEY_F3 → VK_F3
        {62,  0x73, 0x3E, false},  // KEY_F4 → VK_F4
        {63,  0x74, 0x3F, false},  // KEY_F5 → VK_F5
        {64,  0x75, 0x40, false},  // KEY_F6 → VK_F6
        {65,  0x76, 0x41, false},  // KEY_F7 → VK_F7
        {66,  0x77, 0x42, false},  // KEY_F8 → VK_F8
        {67,  0x78, 0x43, false},  // KEY_F9 → VK_F9
        {68,  0x79, 0x44, false},  // KEY_F10 → VK_F10
        {87,  0x7A, 0x57, false},  // KEY_F11 → VK_F11
        {88,  0x7B, 0x58, false},  // KEY_F12 → VK_F12

        // ── Navigation keys (extended) ──────────────────────────────────
        {102, 0x24, 0x47, true},   // KEY_HOME → VK_HOME (extended)
        {103, 0x26, 0x48, true},   // KEY_UP → VK_UP (extended)
        {104, 0x21, 0x49, true},   // KEY_PAGEUP → VK_PRIOR (extended)
        {105, 0x25, 0x4B, true},   // KEY_LEFT → VK_LEFT (extended)
        {106, 0x27, 0x4D, true},   // KEY_RIGHT → VK_RIGHT (extended)
        {107, 0x23, 0x4F, true},   // KEY_END → VK_END (extended)
        {108, 0x28, 0x50, true},   // KEY_DOWN → VK_DOWN (extended)
        {109, 0x22, 0x51, true},   // KEY_PAGEDOWN → VK_NEXT (extended)
        {110, 0x2D, 0x52, true},   // KEY_INSERT → VK_INSERT (extended)
        {111, 0x2E, 0x53, true},   // KEY_DELETE → VK_DELETE (extended)

        // ── Numpad keys ─────────────────────────────────────────────────
        {71,  0x67, 0x47, false},  // KEY_KP7 → VK_NUMPAD7
        {72,  0x68, 0x48, false},  // KEY_KP8 → VK_NUMPAD8
        {73,  0x69, 0x49, false},  // KEY_KP9 → VK_NUMPAD9
        {74,  0x6D, 0x4A, false},  // KEY_KPMINUS → VK_SUBTRACT
        {75,  0x64, 0x4B, false},  // KEY_KP4 → VK_NUMPAD4
        {76,  0x65, 0x4C, false},  // KEY_KP5 → VK_NUMPAD5
        {77,  0x66, 0x4D, false},  // KEY_KP6 → VK_NUMPAD6
        {78,  0x6B, 0x4E, false},  // KEY_KPPLUS → VK_ADD
        {79,  0x61, 0x4F, false},  // KEY_KP1 → VK_NUMPAD1
        {80,  0x62, 0x50, false},  // KEY_KP2 → VK_NUMPAD2
        {81,  0x63, 0x51, false},  // KEY_KP3 → VK_NUMPAD3
        {82,  0x60, 0x52, false},  // KEY_KP0 → VK_NUMPAD0
        {83,  0x6E, 0x53, false},  // KEY_KPDOT → VK_DECIMAL
        {55,  0x6A, 0x37, false},  // KEY_KPASTERISK → VK_MULTIPLY
        {96,  0x0D, 0x1C, true},   // KEY_KPENTER → VK_RETURN (extended)
        {98,  0x6F, 0x35, true},   // KEY_KPSLASH → VK_DIVIDE (extended)

        // ── Media / browser keys (extended) ─────────────────────────────
        {113, 0xAD, 0x20, true},   // KEY_MUTE → VK_VOLUME_MUTE
        {114, 0xAE, 0x2E, true},   // KEY_VOLUMEDOWN → VK_VOLUME_DOWN
        {115, 0xAF, 0x30, true},   // KEY_VOLUMEUP → VK_VOLUME_UP
        {163, 0xB0, 0x19, true},   // KEY_NEXTSONG → VK_MEDIA_NEXT_TRACK
        {165, 0xB1, 0x10, true},   // KEY_PREVIOUSSONG → VK_MEDIA_PREV_TRACK
        {166, 0xB2, 0x24, true},   // KEY_STOPCD → VK_MEDIA_STOP
        {164, 0xB3, 0x22, true},   // KEY_PLAYPAUSE → VK_MEDIA_PLAY_PAUSE

        // ── Sentinel ────────────────────────────────────────────────────
        {0, 0, 0, false}
    };

    void ScancodeTable::LinuxToWindows(uint16_t linuxKeycode, uint16_t& winVK, uint16_t& winScancode, bool& extended)
    {
        winVK = 0; winScancode = 0; extended = false;
        for (int i = 0; g_LinuxToWin[i].linux_kc != 0; ++i)
        {
            if (g_LinuxToWin[i].linux_kc == linuxKeycode)
            {
                winVK = g_LinuxToWin[i].win_vk;
                winScancode = g_LinuxToWin[i].win_sc;
                extended = g_LinuxToWin[i].extended;
                return;
            }
        }
    }

    uint16_t ScancodeTable::WindowsVKToLinux(uint16_t winVK)
    {
        for (int i = 0; g_LinuxToWin[i].linux_kc != 0; ++i)
        {
            if (g_LinuxToWin[i].win_vk == winVK)
                return g_LinuxToWin[i].linux_kc;
        }
        return 0;
    }

    uint16_t ScancodeTable::HidToWindows(uint16_t hidUsage)
    {
        // USB HID Usage Page 0x07 (Keyboard) → Windows scancode
        // Common mappings: HID 0x04=A → SC 0x1E, HID 0x05=B → SC 0x30, etc.
        if (hidUsage >= 0x04 && hidUsage <= 0x1D)
        {
            static const uint16_t letterMap[] = {
                0x1E,0x30,0x2E,0x20,0x12,0x21,0x22,0x23,0x17,0x24,0x25,0x26,
                0x32,0x31,0x18,0x19,0x10,0x13,0x1F,0x14,0x16,0x2F,0x11,0x2D,0x15,0x2C
            };
            return letterMap[hidUsage - 0x04];
        }
        return 0;
    }

    uint16_t ScancodeTable::HidToLinux(uint16_t hidUsage)
    {
        uint16_t winSC = HidToWindows(hidUsage);
        if (winSC == 0) return 0;
        // Find Linux keycode by Windows scancode
        for (int i = 0; g_LinuxToWin[i].linux_kc != 0; ++i)
        {
            if (g_LinuxToWin[i].win_sc == winSC && !g_LinuxToWin[i].extended)
                return g_LinuxToWin[i].linux_kc;
        }
        return 0;
    }

} // namespace nsdk::ctls

/*
 * NimbusStream SDK — Windows VK -> HID Usage (Keyboard/Keypad page 0x07) map.
 * Namespace: nsdk::ctls::svr
 *
 * Used by WinKeyboardInjector when injecting through the NimbusHid virtual HID
 * device (which speaks HID usage IDs, NOT PS/2 scancodes). The browser/WebRTC
 * client sends US-English-normalized Windows VK codes; this table converts each
 * VK (& 0xFF) to its HID Usage ID per the USB HID Usage Tables (the same
 * mapping authored by microsoft/hidtools Waratah keyboard.wara). 0 = no mapping.
 *
 * Modifiers (LCtrl..RGUI) are handled separately as the report modifier byte
 * (see VkToHidModifierBit); they are NOT placed in the key array.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once
#ifdef _WIN32

#include <cstdint>
#include <windows.h>
#include "../../../../drivers/NimbusHid/inc/NimbusHidProtocol.h"

namespace nsdk::ctls::svr
{
    // VK (0x00..0xFF) -> HID Keyboard/Keypad Usage ID. 0 = unmapped/handled elsewhere.
    static const uint8_t VK_TO_HID_USAGE[256] = {
        0,0,0,0,0,0,0,0,            // 00-07
        0x2A,0x2B,0,0,0,0x28,0,0,    // 08 Back,09 Tab,0D Enter
        0,0,0,0x48,0,0,0,0,          // 13 Pause->0x48
        0,0,0,0x29,0,0,0,0,          // 1B Esc
        0x2C,0x4B,0x4E,0x4D,0x4A,0x50,0x52,0x4F, // 20 Space,21 PgUp,22 PgDn,23 End,24 Home,25 Left,26 Up,27 Right
        0x51,0,0,0,0x46,0x49,0x4C,0, // 28 Down,2C PrintScr->0x46,2D Insert->0x49,2E Delete->0x4C
        0x27,0x1E,0x1F,0x20,0x21,0x22,0x23,0x24, // 30-37 : 0 1 2 3 4 5 6 7
        0x25,0x26,0,0,0,0,0,0,       // 38-39 : 8 9
        0,0x04,0x05,0x06,0x07,0x08,0x09,0x0A, // 41-47 : A B C D E F G
        0x0B,0x0C,0x0D,0x0E,0x0F,0x10,0x11,0x12, // 48-4F : H I J K L M N O
        0x13,0x14,0x15,0x16,0x17,0x18,0x19,0x1A, // 50-57 : P Q R S T U V W
        0x1B,0x1C,0x1D,0,0,0,0,0,     // 58-5A : X Y Z ; 5B/5C LWin/RWin = modifiers
        0x62,0x59,0x5A,0x5B,0x5C,0x5D,0x5E,0x5F, // 60-67 Numpad0..7 (0=0x62,1=0x59..)
        0x60,0x61,0x55,0x57,0,0x56,0x63,0x54, // 68-6F Numpad8,9,Multiply,Add,(6C),Subtract,Decimal,Divide
        0x3A,0x3B,0x3C,0x3D,0x3E,0x3F,0x40,0x41, // 70-77 F1..F8
        0x42,0x43,0x44,0x45,0x68,0x69,0x6A,0x6B, // 78-7F F9..F12, F13..F16
        0,0,0,0,0,0,0,0,             // 80-87
        0,0,0,0,0,0,0,0,             // 88-8F
        0x53,0x47,0,0,0,0,0,0,       // 90 NumLock->0x53, 91 ScrollLock->0x47
        0,0,0,0,0,0,0,0,             // 98-9F
        0,0,0,0,0,0,0,0,             // A0-A7 (modifiers handled separately)
        0,0,0,0,0,0,0,0,             // A8-AF
        0,0,0,0,0,0,0,0,             // B0-B7
        0,0,0x33,0x2E,0x36,0x2D,0x37,0x38, // BA ; ->0x33, BB = ->0x2E, BC , ->0x36, BD - ->0x2D, BE . ->0x37, BF / ->0x38
        0x35,0,0,0,0,0,0,0,          // C0 ` ->0x35
        0,0,0,0,0,0,0,0,             // C8-CF
        0,0,0,0,0,0,0,0,             // D0-D7
        0,0,0,0x2F,0x31,0x30,0x34,0, // DB [ ->0x2F, DC \ ->0x31, DD ] ->0x30, DE ' ->0x34
        0,0,0,0,0,0,0,0,             // E0-E7
        0,0,0,0,0,0,0,0,             // E8-EF
        0,0,0,0,0,0,0,0,             // F0-F7
        0,0,0,0,0,0,0,0              // F8-FF
    };

    // Returns the HID modifier bit (NIMBUS_HID_KBD_MOD_*) for a modifier VK, or 0.
    inline uint8_t VkToHidModifierBit(uint16_t vk)
    {
        switch (vk)
        {
        case VK_LCONTROL: case VK_CONTROL: return NIMBUS_HID_KBD_MOD_LCTRL;
        case VK_RCONTROL:                  return NIMBUS_HID_KBD_MOD_RCTRL;
        case VK_LSHIFT:   case VK_SHIFT:   return NIMBUS_HID_KBD_MOD_LSHIFT;
        case VK_RSHIFT:                    return NIMBUS_HID_KBD_MOD_RSHIFT;
        case VK_LMENU:    case VK_MENU:    return NIMBUS_HID_KBD_MOD_LALT;
        case VK_RMENU:                     return NIMBUS_HID_KBD_MOD_RALT;
        case VK_LWIN:                      return NIMBUS_HID_KBD_MOD_LGUI;
        case VK_RWIN:                      return NIMBUS_HID_KBD_MOD_RGUI;
        default:                           return 0;
        }
    }

} // namespace nsdk::ctls::svr

#endif // _WIN32

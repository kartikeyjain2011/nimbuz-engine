/*
 * NimbusStream SDK — Keyboard Layout Mapping Table Implementation
 * Namespace: nsdk::ctls
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "KeyLayoutTable.h"

namespace nsdk::ctls
{
    // Scancode → character for each layout (scancodes 0x10-0x32, first two rows)
    // QWERTY row 1: Q W E R T Y U I O P
    // AZERTY row 1: A Z E R T Y U I O P
    // QWERTZ row 1: Q W E R T Z U I O P
    static const char g_LayoutChars[3][26] = {
        // QWERTY: scancodes 0x10-0x19 (row1), 0x1E-0x26 (row2), 0x2C-0x32 (row3)
        {'q','w','e','r','t','y','u','i','o','p', 'a','s','d','f','g','h','j','k','l', 'z','x','c','v','b','n','m'},
        // AZERTY
        {'a','z','e','r','t','y','u','i','o','p', 'q','s','d','f','g','h','j','k','l', 'w','x','c','v','b','n','m'},
        // QWERTZ
        {'q','w','e','r','t','z','u','i','o','p', 'a','s','d','f','g','h','j','k','l', 'y','x','c','v','b','n','m'},
    };

    // Scancode offsets for the three keyboard rows
    static const uint16_t g_Row1Start = 0x10; // Q row (10 keys)
    static const uint16_t g_Row2Start = 0x1E; // A row (9 keys)
    static const uint16_t g_Row3Start = 0x2C; // Z row (7 keys)

    static int ScancodeToIndex(uint16_t sc)
    {
        if (sc >= g_Row1Start && sc < g_Row1Start + 10) return sc - g_Row1Start;
        if (sc >= g_Row2Start && sc < g_Row2Start + 9) return 10 + (sc - g_Row2Start);
        if (sc >= g_Row3Start && sc < g_Row3Start + 7) return 19 + (sc - g_Row3Start);
        return -1;
    }

    static uint16_t IndexToScancode(int idx)
    {
        if (idx < 10) return g_Row1Start + static_cast<uint16_t>(idx);
        if (idx < 19) return g_Row2Start + static_cast<uint16_t>(idx - 10);
        if (idx < 26) return g_Row3Start + static_cast<uint16_t>(idx - 19);
        return 0;
    }

    uint16_t KeyLayoutTable::TranslateScancode(uint16_t scancode, KeyboardLayout from, KeyboardLayout to)
    {
        if (from == to) return scancode;
        int idx = ScancodeToIndex(scancode);
        if (idx < 0) return scancode; // Non-letter key, no translation needed

        char ch = g_LayoutChars[static_cast<int>(from)][idx];
        // Find this character in the target layout
        for (int i = 0; i < 26; ++i)
        {
            if (g_LayoutChars[static_cast<int>(to)][i] == ch)
                return IndexToScancode(i);
        }
        return scancode;
    }

    char KeyLayoutTable::ScancodeToChar(uint16_t scancode, KeyboardLayout layout)
    {
        int idx = ScancodeToIndex(scancode);
        if (idx < 0 || idx >= 26) return '\0';
        return g_LayoutChars[static_cast<int>(layout)][idx];
    }

} // namespace nsdk::ctls

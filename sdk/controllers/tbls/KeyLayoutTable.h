/*
 * NimbusStream SDK — Keyboard Layout Mapping Table
 * Namespace: nsdk::ctls
 *
 * QWERTY, AZERTY, QWERTZ layout tables for layout-aware key translation.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>

namespace nsdk::ctls
{
    enum class KeyboardLayout : uint8_t { QWERTY = 0, AZERTY, QWERTZ, Count };

    class KeyLayoutTable
    {
    public:
        // Translate a scancode from one layout to another
        static uint16_t TranslateScancode(uint16_t scancode, KeyboardLayout from, KeyboardLayout to);
        // Get the character for a scancode in a given layout (unshifted)
        static char ScancodeToChar(uint16_t scancode, KeyboardLayout layout);
    };

} // namespace nsdk::ctls

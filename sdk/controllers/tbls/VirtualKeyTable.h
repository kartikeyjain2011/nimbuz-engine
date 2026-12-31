/*
 * NimbusStream SDK — Virtual Key to Scancode Table
 * AMD ref: controllers/tbls/WindowsToX11KeyTable.h (partial)
 * Namespace: nsdk::ctls
 *
 * Windows VK_* to hardware scancode conversion table.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>

namespace nsdk::ctls
{
    class VirtualKeyTable
    {
    public:
        static uint16_t VKToScancode(uint16_t vk);
        static uint16_t ScancodeToVK(uint16_t scancode);
        static bool IsExtendedKey(uint16_t vk);
        static int GetTableSize();
    };

} // namespace nsdk::ctls

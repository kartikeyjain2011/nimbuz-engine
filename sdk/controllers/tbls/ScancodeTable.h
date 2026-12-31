/*
 * NimbusStream SDK — USB HID to Platform Scancode Mapping
 * AMD ref: controllers/tbls/X11ToWindowsScanCodeTable.h + WindowsToX11KeyTable.h
 * Namespace: nsdk::ctls
 *
 * Static lookup table: USB HID usage → Windows scancode → Linux keycode.
 * Used by keyboard controllers for cross-platform key translation.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>

namespace nsdk::ctls
{
    class ScancodeTable
    {
    public:
        static void LinuxToWindows(uint16_t linuxKeycode, uint16_t& winVK, uint16_t& winScancode, bool& extended);
        static uint16_t WindowsVKToLinux(uint16_t winVK);
        static uint16_t HidToWindows(uint16_t hidUsage);
        static uint16_t HidToLinux(uint16_t hidUsage);
    };

} // namespace nsdk::ctls

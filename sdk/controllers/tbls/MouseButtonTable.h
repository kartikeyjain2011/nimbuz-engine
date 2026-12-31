/*
 * NimbusStream SDK — Mouse Button Code Table
 * Namespace: nsdk::ctls
 *
 * Left/Right/Middle/Side1/Side2 button mapping across platforms.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>

namespace nsdk::ctls
{
    enum class MouseButtonCode : uint8_t
    {
        Left = 0, Right, Middle, Side1, Side2, Count
    };

    class MouseButtonTable
    {
    public:
        static uint16_t ToWindowsFlag(MouseButtonCode button, bool down);
        static uint16_t ToEvdevCode(MouseButtonCode button);
        static uint8_t  ToX11Button(MouseButtonCode button);
        static MouseButtonCode FromEvdevCode(uint16_t code);
    };

} // namespace nsdk::ctls

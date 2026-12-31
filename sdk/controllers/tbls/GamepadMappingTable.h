/*
 * NimbusStream SDK — Gamepad Button/Axis Mapping Table
 * Namespace: nsdk::ctls
 *
 * SDL GameController DB compatible mapping.
 * Maps XInput buttons to standard gamepad layout.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>

namespace nsdk::ctls
{
    enum class GamepadButton : uint16_t
    {
        A = 0, B, X, Y,
        LeftShoulder, RightShoulder,
        Back, Start, Guide,
        LeftThumb, RightThumb,
        DpadUp, DpadDown, DpadLeft, DpadRight,
        Count
    };

    enum class GamepadAxis : uint8_t
    {
        LeftX = 0, LeftY, RightX, RightY,
        LeftTrigger, RightTrigger,
        Count
    };

    class GamepadMappingTable
    {
    public:
        static uint16_t XInputButtonToStandard(uint16_t xinputButton);
        static uint16_t StandardToXInputButton(GamepadButton button);
        static uint16_t EvdevButtonToStandard(uint16_t evdevButton);
        static uint16_t StandardToEvdevButton(GamepadButton button);
    };

} // namespace nsdk::ctls

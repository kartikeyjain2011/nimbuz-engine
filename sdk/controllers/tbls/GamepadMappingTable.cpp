/*
 * NimbusStream SDK — Gamepad Mapping Table Implementation
 * Namespace: nsdk::ctls
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "GamepadMappingTable.h"

// XInput button flags
#define XI_DPAD_UP      0x0001
#define XI_DPAD_DOWN    0x0002
#define XI_DPAD_LEFT    0x0004
#define XI_DPAD_RIGHT   0x0008
#define XI_START        0x0010
#define XI_BACK         0x0020
#define XI_LEFT_THUMB   0x0040
#define XI_RIGHT_THUMB  0x0080
#define XI_LEFT_SHOULDER  0x0100
#define XI_RIGHT_SHOULDER 0x0200
#define XI_A            0x1000
#define XI_B            0x2000
#define XI_X            0x4000
#define XI_Y            0x8000

// Linux evdev button codes
#define EV_BTN_SOUTH    0x130
#define EV_BTN_EAST     0x131
#define EV_BTN_NORTH    0x133
#define EV_BTN_WEST     0x134
#define EV_BTN_TL       0x136
#define EV_BTN_TR       0x137
#define EV_BTN_SELECT   0x13A
#define EV_BTN_START    0x13B
#define EV_BTN_THUMBL   0x13D
#define EV_BTN_THUMBR   0x13E

namespace nsdk::ctls
{
    struct ButtonMapEntry { uint16_t platform; GamepadButton standard; };

    static const ButtonMapEntry g_XInputMap[] = {
        {XI_A, GamepadButton::A}, {XI_B, GamepadButton::B},
        {XI_X, GamepadButton::X}, {XI_Y, GamepadButton::Y},
        {XI_LEFT_SHOULDER, GamepadButton::LeftShoulder}, {XI_RIGHT_SHOULDER, GamepadButton::RightShoulder},
        {XI_BACK, GamepadButton::Back}, {XI_START, GamepadButton::Start},
        {XI_LEFT_THUMB, GamepadButton::LeftThumb}, {XI_RIGHT_THUMB, GamepadButton::RightThumb},
        {XI_DPAD_UP, GamepadButton::DpadUp}, {XI_DPAD_DOWN, GamepadButton::DpadDown},
        {XI_DPAD_LEFT, GamepadButton::DpadLeft}, {XI_DPAD_RIGHT, GamepadButton::DpadRight},
        {0, GamepadButton::Count}
    };

    static const ButtonMapEntry g_EvdevMap[] = {
        {EV_BTN_SOUTH, GamepadButton::A}, {EV_BTN_EAST, GamepadButton::B},
        {EV_BTN_WEST, GamepadButton::X}, {EV_BTN_NORTH, GamepadButton::Y},
        {EV_BTN_TL, GamepadButton::LeftShoulder}, {EV_BTN_TR, GamepadButton::RightShoulder},
        {EV_BTN_SELECT, GamepadButton::Back}, {EV_BTN_START, GamepadButton::Start},
        {EV_BTN_THUMBL, GamepadButton::LeftThumb}, {EV_BTN_THUMBR, GamepadButton::RightThumb},
        {0, GamepadButton::Count}
    };

    uint16_t GamepadMappingTable::XInputButtonToStandard(uint16_t xinputButton)
    {
        for (int i = 0; g_XInputMap[i].platform != 0; ++i)
            if (g_XInputMap[i].platform == xinputButton) return static_cast<uint16_t>(g_XInputMap[i].standard);
        return static_cast<uint16_t>(GamepadButton::Count);
    }

    uint16_t GamepadMappingTable::StandardToXInputButton(GamepadButton button)
    {
        for (int i = 0; g_XInputMap[i].platform != 0; ++i)
            if (g_XInputMap[i].standard == button) return g_XInputMap[i].platform;
        return 0;
    }

    uint16_t GamepadMappingTable::EvdevButtonToStandard(uint16_t evdevButton)
    {
        for (int i = 0; g_EvdevMap[i].platform != 0; ++i)
            if (g_EvdevMap[i].platform == evdevButton) return static_cast<uint16_t>(g_EvdevMap[i].standard);
        return static_cast<uint16_t>(GamepadButton::Count);
    }

    uint16_t GamepadMappingTable::StandardToEvdevButton(GamepadButton button)
    {
        for (int i = 0; g_EvdevMap[i].platform != 0; ++i)
            if (g_EvdevMap[i].standard == button) return g_EvdevMap[i].platform;
        return 0;
    }

} // namespace nsdk::ctls

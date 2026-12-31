// First byte of every binary input message, on the "hid" and "hid-state"
// DataChannels. Must match frontend/web-app/lib/streamInput.ts.
// MIT License - Copyright (c) 2025 NimbusPlay
#pragma once

#include <cstdint>

namespace nsdk::transport_webrtc::InputMsgType
{
    constexpr uint8_t KEY_DOWN          = 1;
    constexpr uint8_t KEY_UP            = 2;
    constexpr uint8_t MOUSE_MOVE_REL    = 3;
    constexpr uint8_t MOUSE_MOVE_ABS    = 4;
    constexpr uint8_t MOUSE_BUTTON_DOWN = 5;
    constexpr uint8_t MOUSE_BUTTON_UP   = 6;
    constexpr uint8_t MOUSE_WHEEL       = 7;
    constexpr uint8_t GAMEPAD_BUTTON    = 8;
    constexpr uint8_t GAMEPAD_AXIS      = 9;
    constexpr uint8_t TOUCH             = 10;
    constexpr uint8_t GAMEPAD_MOTION    = 11;
    constexpr uint8_t GAMEPAD_CONNECT   = 12;
    constexpr uint8_t GAMEPAD_DISCONNECT = 13;
    constexpr uint8_t KEY_REPEAT        = 14;
    constexpr uint8_t GAMEPAD_ATTACH    = 15;
    constexpr uint8_t GAMEPAD_ATTACH_RESULT = 16;
    constexpr uint8_t GAMEPAD_KEEPALIVE = 17;
    constexpr uint8_t GAMEPAD_RUMBLE    = 18; // "hid-state" channel, to the browser
    constexpr uint8_t GAMEPAD_ANALOG    = 19; // "hid-state" channel only
}

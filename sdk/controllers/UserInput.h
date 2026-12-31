/*
 * NimbusStream SDK — User Input Event IDs & Constants
 * AMD ref: sdk/controllers/UserInput.h (ssdk::ctls)
 * Namespace: nsdk::ctls
 *
 * String-based event ID system for all input devices.
 * AMD uses hierarchical string IDs like "/mouse/pos", "/keyboard/keys",
 * "/ctrlGame0/in/joystickL/val" for routing events through the transport.
 *
 * Each device type has a set of event IDs that identify specific inputs.
 * Events are sent as (eventID, CtlEvent) pairs through the transport layer.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>

namespace nsdk::ctls
{
    // -------------------------------------------------------------------------
    // Device IDs — identify the source device
    // AMD: ssdk::ctls::DEVICE_*
    // -------------------------------------------------------------------------
    extern const char* DEVICE_HMD;
    extern const char* DEVICE_PC;
    extern const char* DEVICE_REDIRECT;
    extern const char* DEVICE_CONTROLLER_LEFT;
    extern const char* DEVICE_CONTROLLER_RIGHT;
    extern const char* DEVICE_MOUSE;
    extern const char* DEVICE_TOUCHSCREEN;
    extern const char* DEVICE_KEYBOARD;
    extern const char* DEVICE_GAME_CONTROLLER;      // Append index: "/ctrlGame0", "/ctrlGame1"

    // -------------------------------------------------------------------------
    // Pose/Battery IDs — concatenate to device ID
    // -------------------------------------------------------------------------
    extern const char* DEVICE_POSE;                 // CtlPose
    extern const char* DEVICE_BATTERY;              // float 0.0-1.0

    // -------------------------------------------------------------------------
    // Generic controller sub-IDs
    // -------------------------------------------------------------------------
    extern const char* DEVICE_CTRL_TOUCH;
    extern const char* DEVICE_CTRL_CLICK;
    extern const char* DEVICE_CTRL_VAL;

    // -------------------------------------------------------------------------
    // VR Controller IDs — concatenate to device ID
    // -------------------------------------------------------------------------
    extern const char* DEVICE_CTRL_TRIGGER;
    extern const char* DEVICE_CTRL_TRIGGER_CLICK;   // bool
    extern const char* DEVICE_CTRL_TRIGGER_TOUCH;   // bool
    extern const char* DEVICE_CTRL_TRIGGER_VALUE;   // float 0.0-1.0

    extern const char* DEVICE_CTRL_SYSTEM;
    extern const char* DEVICE_CTRL_SYSTEM_CLICK;    // bool

    extern const char* DEVICE_CTRL_APPMENU;
    extern const char* DEVICE_CTRL_APPMENU_CLICK;   // bool

    extern const char* DEVICE_CTRL_MODE;
    extern const char* DEVICE_CTRL_MODE_CLICK;      // bool

    extern const char* DEVICE_CTRL_GRIP;
    extern const char* DEVICE_CTRL_GRIP_CLICK;      // bool
    extern const char* DEVICE_CTRL_GRIP_TOUCH;      // bool
    extern const char* DEVICE_CTRL_GRIP_VALUE;      // float 0.0-1.0

    extern const char* DEVICE_CTRL_JOYSTICK;
    extern const char* DEVICE_CTRL_JOYSTICK_VALUE;  // Float2D(x, y)
    extern const char* DEVICE_CTRL_JOYSTICK_CLICK;  // bool
    extern const char* DEVICE_CTRL_JOYSTICK_TOUCH;  // bool

    extern const char* DEVICE_CTRL_TRACKPAD;
    extern const char* DEVICE_CTRL_TRACKPAD_VALUE;  // Float2D(x, y)
    extern const char* DEVICE_CTRL_TRACKPAD_CLICK;  // bool
    extern const char* DEVICE_CTRL_TRACKPAD_TOUCH;  // bool

    extern const char* DEVICE_CTRL_VOLUME_UP;
    extern const char* DEVICE_CTRL_VOLUME_UP_CLICK;
    extern const char* DEVICE_CTRL_VOLUME_DOWN;
    extern const char* DEVICE_CTRL_VOLUME_DOWN_CLICK;

    extern const char* DEVICE_CTRL_DPAD_UP;
    extern const char* DEVICE_CTRL_DPAD_UP_CLICK;
    extern const char* DEVICE_CTRL_DPAD_UP_TOUCH;
    extern const char* DEVICE_CTRL_DPAD_DOWN;
    extern const char* DEVICE_CTRL_DPAD_DOWN_CLICK;
    extern const char* DEVICE_CTRL_DPAD_DOWN_TOUCH;
    extern const char* DEVICE_CTRL_DPAD_LEFT;
    extern const char* DEVICE_CTRL_DPAD_LEFT_CLICK;
    extern const char* DEVICE_CTRL_DPAD_LEFT_TOUCH;
    extern const char* DEVICE_CTRL_DPAD_RIGHT;
    extern const char* DEVICE_CTRL_DPAD_RIGHT_CLICK;
    extern const char* DEVICE_CTRL_DPAD_RIGHT_TOUCH;

    extern const char* DEVICE_CTRL_X;
    extern const char* DEVICE_CTRL_X_CLICK;
    extern const char* DEVICE_CTRL_X_TOUCH;
    extern const char* DEVICE_CTRL_Y;
    extern const char* DEVICE_CTRL_Y_CLICK;
    extern const char* DEVICE_CTRL_Y_TOUCH;
    extern const char* DEVICE_CTRL_A;
    extern const char* DEVICE_CTRL_A_CLICK;
    extern const char* DEVICE_CTRL_A_TOUCH;
    extern const char* DEVICE_CTRL_B;
    extern const char* DEVICE_CTRL_B_CLICK;
    extern const char* DEVICE_CTRL_B_TOUCH;

    extern const double DEVICE_CTRL_HAPTIC_LOWFREQUENCYTHRESHOLD;
    extern const char* DEVICE_CTRL_HAPTIC;          // Float3D(amplitude, frequency, duration)

    // -------------------------------------------------------------------------
    // Mouse event IDs
    // -------------------------------------------------------------------------
    extern const uint64_t DEVICE_MOUSE_POS_ABSOLUTE;    // Flag: absolute position mode
    extern const char* DEVICE_MOUSE_POS;                // Float2D(x, y), normalized 0.0-1.0
    extern const char* DEVICE_MOUSE_L;
    extern const char* DEVICE_MOUSE_L_CLICK;            // bool
    extern const char* DEVICE_MOUSE_R;
    extern const char* DEVICE_MOUSE_R_CLICK;            // bool
    extern const char* DEVICE_MOUSE_M;
    extern const char* DEVICE_MOUSE_M_CLICK;            // bool
    extern const char* DEVICE_MOUSE_M_TRACK;            // int64_t — wheel delta (120 per click)
    extern const char* DEVICE_MOUSE_X1;
    extern const char* DEVICE_MOUSE_X1_CLICK;           // bool — back (X1)
    extern const char* DEVICE_MOUSE_X2;
    extern const char* DEVICE_MOUSE_X2_CLICK;           // bool — forward (X2)
    extern const char* DEVICE_MOUSE_H_TRACK;            // int64_t — horizontal wheel (120 per click)

    // -------------------------------------------------------------------------
    // Touchscreen event IDs
    // -------------------------------------------------------------------------
    extern const char* DEVICE_TOUCHSCREEN_TOUCH;        // Float2D(x, y), normalized 0.0-1.0

    // -------------------------------------------------------------------------
    // Keyboard event IDs
    // -------------------------------------------------------------------------
    extern const uint64_t DEVICE_KEYBOARD_UP;           // Flag: key release
    extern const uint64_t DEVICE_KEYBOARD_EXTENDED;     // Flag: extended key
    extern const uint64_t DEVICE_KEYBOARD_NO_SCANCODE;  // Flag: no scancode available
    extern const char* DEVICE_KEYBOARD_KEYS;            // int64_t: low16=VK, next16=scancode, high32=flags
    extern const char* DEVICE_KEYBOARD_CHARACTER;       // int64_t: unicode character

    // -------------------------------------------------------------------------
    // Game Controller IDs — concatenate to device ID
    // -------------------------------------------------------------------------
    extern const char* DEVICE_CTRL_TRIGGER_LEFT;
    extern const char* DEVICE_CTRL_TRIGGER_LEFT_VALUE;  // float 0.0-1.0
    extern const char* DEVICE_CTRL_TRIGGER_RIGHT;
    extern const char* DEVICE_CTRL_TRIGGER_RIGHT_VALUE; // float 0.0-1.0

    extern const char* DEVICE_CTRL_JOYSTICK_LEFT;
    extern const char* DEVICE_CTRL_JOYSTICK_LEFT_VALUE; // Float2D(x, y)
    extern const char* DEVICE_CTRL_JOYSTICK_LEFT_CLICK; // bool
    extern const char* DEVICE_CTRL_JOYSTICK_RIGHT;
    extern const char* DEVICE_CTRL_JOYSTICK_RIGHT_VALUE;// Float2D(x, y)
    extern const char* DEVICE_CTRL_JOYSTICK_RIGHT_CLICK;// bool

    extern const char* DEVICE_CTRL_GRIP_LEFT;
    extern const char* DEVICE_CTRL_GRIP_RIGHT;
    extern const char* DEVICE_CTRL_GRIP_LEFT_CLICK;
    extern const char* DEVICE_CTRL_GRIP_RIGHT_CLICK;

    extern const char* DEVICE_CTRL_HAPTIC_STATE;        // Float2D(left, right) rumble

    // -------------------------------------------------------------------------
    // Device properties (wchar_t* keys for property storage)
    // -------------------------------------------------------------------------
    extern const char* DEVICE_DOF;                      // int: 3 or 6 degrees of freedom
    extern const char* DEVICE_DESCRIPTION;              // string: device description

    // -------------------------------------------------------------------------
    // Cursor bitmap properties
    // -------------------------------------------------------------------------
    extern const char* CURSOR_HOTSPOT;                  // Point: cursor hotspot
    extern const char* CURSOR_MONOCHROME;               // bool: monochrome cursor (XOR render)
    extern const char* CURSOR_SCREEN_RESOLUTION;        // Size: capture screen resolution

} // namespace nsdk::ctls

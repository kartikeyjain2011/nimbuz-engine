/*
 * NimbusStream SDK — User Input Event IDs (Implementation)
 * AMD ref: sdk/controllers/UserInput.cpp (ssdk::ctls)
 * Namespace: nsdk::ctls
 *
 * Defines all string-based event ID constants used across the input system.
 * These strings are sent over the wire as event identifiers.
 *
 * CRITICAL: Event sub-IDs (DEVICE_MOUSE_POS, DEVICE_KEYBOARD_KEYS, etc.)
 * are concatenated to device IDs to form full control IDs:
 *   DEVICE_MOUSE + DEVICE_MOUSE_POS = "/mouse" + "/in/pos" = "/mouse/in/pos"
 * The ControllerManager parses these by splitting on the second '/'.
 *
 * CRITICAL: Keyboard flags use bits 32+ to avoid colliding with the
 * VK code (bits 0-15) and scancode (bits 16-23) packed in the low 32 bits.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "UserInput.h"

namespace nsdk::ctls
{
    // -------------------------------------------------------------------------
    // Device IDs — identify the source device
    // AMD: "/hmd", "/pc", "/redirect", "/ctrlLeft", "/ctrlRight",
    //      "/mouse", "/tchScr", "/keyboard", "/ctrlGame"
    // -------------------------------------------------------------------------
    const char* DEVICE_HMD                  = "/hmd";
    const char* DEVICE_PC                   = "/pc";
    const char* DEVICE_REDIRECT             = "/redirect";
    const char* DEVICE_CONTROLLER_LEFT      = "/ctrlLeft";
    const char* DEVICE_CONTROLLER_RIGHT     = "/ctrlRight";
    const char* DEVICE_MOUSE                = "/mouse";
    const char* DEVICE_TOUCHSCREEN          = "/tchScr";
    const char* DEVICE_KEYBOARD             = "/keyboard";
    const char* DEVICE_GAME_CONTROLLER      = "/ctrlGame";

    // -------------------------------------------------------------------------
    // Pose/Battery — concatenate to device ID
    // -------------------------------------------------------------------------
    const char* DEVICE_POSE                 = "/pose";
    const char* DEVICE_BATTERY              = "/battery";

    // -------------------------------------------------------------------------
    // Generic controller sub-IDs
    // -------------------------------------------------------------------------
    const char* DEVICE_CTRL_TOUCH           = "/touch";
    const char* DEVICE_CTRL_CLICK           = "/click";
    const char* DEVICE_CTRL_VAL             = "/val";

    // -------------------------------------------------------------------------
    // VR Controller IDs — concatenate to device ID
    // AMD: "/in/tr", "/in/tr/click", "/in/tr/touch", "/in/tr/val"
    // -------------------------------------------------------------------------
    const char* DEVICE_CTRL_TRIGGER                 = "/in/tr";
    const char* DEVICE_CTRL_TRIGGER_CLICK           = "/in/tr/click";
    const char* DEVICE_CTRL_TRIGGER_TOUCH           = "/in/tr/touch";
    const char* DEVICE_CTRL_TRIGGER_VALUE           = "/in/tr/val";

    const char* DEVICE_CTRL_SYSTEM                  = "/in/sys";
    const char* DEVICE_CTRL_SYSTEM_CLICK            = "/in/sys/click";

    const char* DEVICE_CTRL_APPMENU                 = "/in/menu";
    const char* DEVICE_CTRL_APPMENU_CLICK           = "/in/menu/click";

    const char* DEVICE_CTRL_MODE                    = "/in/mode";
    const char* DEVICE_CTRL_MODE_CLICK              = "/in/mode/click";

    const char* DEVICE_CTRL_GRIP                    = "/in/grip";
    const char* DEVICE_CTRL_GRIP_CLICK              = "/in/grip/click";
    const char* DEVICE_CTRL_GRIP_TOUCH              = "/in/grip/touch";
    const char* DEVICE_CTRL_GRIP_VALUE              = "/in/grip/val";

    const char* DEVICE_CTRL_JOYSTICK                = "/in/js";
    const char* DEVICE_CTRL_JOYSTICK_VALUE          = "/in/js/val";
    const char* DEVICE_CTRL_JOYSTICK_CLICK          = "/in/js/click";
    const char* DEVICE_CTRL_JOYSTICK_TOUCH          = "/in/js/touch";

    const char* DEVICE_CTRL_TRACKPAD                = "/in/tp";
    const char* DEVICE_CTRL_TRACKPAD_VALUE          = "/in/tp/val";
    const char* DEVICE_CTRL_TRACKPAD_CLICK          = "/in/tp/click";
    const char* DEVICE_CTRL_TRACKPAD_TOUCH          = "/in/tp/touch";

    const char* DEVICE_CTRL_VOLUME_UP               = "/in/vol/+";
    const char* DEVICE_CTRL_VOLUME_UP_CLICK         = "/in/vol/+/click";
    const char* DEVICE_CTRL_VOLUME_DOWN             = "/in/vol/-";
    const char* DEVICE_CTRL_VOLUME_DOWN_CLICK       = "/in/vol/-/click";

    const char* DEVICE_CTRL_DPAD_UP                 = "/in/dpad/up";
    const char* DEVICE_CTRL_DPAD_UP_CLICK           = "/in/dpad/up/click";
    const char* DEVICE_CTRL_DPAD_UP_TOUCH           = "/in/dpad/up/touch";
    const char* DEVICE_CTRL_DPAD_DOWN               = "/in/dpad/dn";
    const char* DEVICE_CTRL_DPAD_DOWN_CLICK         = "/in/dpad/dn/click";
    const char* DEVICE_CTRL_DPAD_DOWN_TOUCH         = "/in/dpad/dn/touch";
    const char* DEVICE_CTRL_DPAD_LEFT               = "/in/dpad/left";
    const char* DEVICE_CTRL_DPAD_LEFT_CLICK         = "/in/dpad/left/click";
    const char* DEVICE_CTRL_DPAD_LEFT_TOUCH         = "/in/dpad/left/touch";
    const char* DEVICE_CTRL_DPAD_RIGHT              = "/in/dpad/right";
    const char* DEVICE_CTRL_DPAD_RIGHT_CLICK        = "/in/dpad/right/click";
    const char* DEVICE_CTRL_DPAD_RIGHT_TOUCH        = "/in/dpad/right/touch";

    const char* DEVICE_CTRL_X                       = "/in/x";
    const char* DEVICE_CTRL_X_CLICK                 = "/in/x/click";
    const char* DEVICE_CTRL_X_TOUCH                 = "/in/x/touch";
    const char* DEVICE_CTRL_Y                       = "/in/y";
    const char* DEVICE_CTRL_Y_CLICK                 = "/in/y/click";
    const char* DEVICE_CTRL_Y_TOUCH                 = "/in/y/touch";
    const char* DEVICE_CTRL_A                       = "/in/a";
    const char* DEVICE_CTRL_A_CLICK                 = "/in/a/click";
    const char* DEVICE_CTRL_A_TOUCH                 = "/in/a/touch";
    const char* DEVICE_CTRL_B                       = "/in/b";
    const char* DEVICE_CTRL_B_CLICK                 = "/in/b/click";
    const char* DEVICE_CTRL_B_TOUCH                 = "/in/b/touch";

    const double DEVICE_CTRL_HAPTIC_LOWFREQUENCYTHRESHOLD = 100.0;
    const char* DEVICE_CTRL_HAPTIC                  = "/out/haptic";

    // -------------------------------------------------------------------------
    // Mouse event IDs — sub-IDs concatenated to DEVICE_MOUSE
    // AMD: "/in/pos", "/in/l", "/in/l/click", "/in/r/click", "/in/m/click", "/in/m/track"
    // Full ID example: "/mouse" + "/in/pos" = "/mouse/in/pos"
    // -------------------------------------------------------------------------
    const uint64_t DEVICE_MOUSE_POS_ABSOLUTE        = 0x00000001;
    const char* DEVICE_MOUSE_POS                    = "/in/pos";
    const char* DEVICE_MOUSE_L                      = "/in/l";
    const char* DEVICE_MOUSE_L_CLICK                = "/in/l/click";
    const char* DEVICE_MOUSE_R                      = "/in/r";
    const char* DEVICE_MOUSE_R_CLICK                = "/in/r/click";
    const char* DEVICE_MOUSE_M                      = "/in/m";
    const char* DEVICE_MOUSE_M_CLICK                = "/in/m/click";
    const char* DEVICE_MOUSE_M_TRACK                = "/in/m/track";
    // Extra mouse buttons + horizontal wheel (W3C buttons 3/4 = X1/X2 back/fwd).
    const char* DEVICE_MOUSE_X1                     = "/in/x1";
    const char* DEVICE_MOUSE_X1_CLICK               = "/in/x1/click";    // bool — back (X1)
    const char* DEVICE_MOUSE_X2                     = "/in/x2";
    const char* DEVICE_MOUSE_X2_CLICK               = "/in/x2/click";    // bool — forward (X2)
    const char* DEVICE_MOUSE_H_TRACK                = "/in/h/track";     // int64_t — horizontal wheel (120/notch)

    // -------------------------------------------------------------------------
    // Touchscreen event IDs — sub-ID concatenated to DEVICE_TOUCHSCREEN
    // AMD: "/in/tch"
    // Full ID: "/tchScr" + "/in/tch" = "/tchScr/in/tch"
    // -------------------------------------------------------------------------
    const char* DEVICE_TOUCHSCREEN_TOUCH            = "/in/tch";

    // -------------------------------------------------------------------------
    // Keyboard event IDs — sub-IDs concatenated to DEVICE_KEYBOARD
    // AMD: "/in/k", "/in/char"
    // Full ID: "/keyboard" + "/in/k" = "/keyboard/in/k"
    //
    // CRITICAL: Keyboard flags use bits 32+ in the int64_t event value.
    // Low 16 bits = virtual key code
    // Bits 16-23 = scan code
    // Bit 32 = key up flag
    // Bit 33 = extended key flag
    // Bit 34 = no scancode flag
    // AMD: DEVICE_KEYBOARD_UP = 0x100000000 (bit 32)
    // -------------------------------------------------------------------------
    const uint64_t DEVICE_KEYBOARD_UP               = 0x100000000ULL;
    const uint64_t DEVICE_KEYBOARD_EXTENDED         = 0x200000000ULL;
    const uint64_t DEVICE_KEYBOARD_NO_SCANCODE      = 0x400000000ULL;
    const char* DEVICE_KEYBOARD_KEYS                = "/in/k";
    const char* DEVICE_KEYBOARD_CHARACTER           = "/in/char";

    // -------------------------------------------------------------------------
    // Game Controller IDs — sub-IDs concatenated to device ID
    // AMD: "/in/tr/l/val", "/in/tr/r/val", "/in/js/l/val", etc.
    // Full ID: "/ctrlGame0" + "/in/tr/l/val" = "/ctrlGame0/in/tr/l/val"
    // -------------------------------------------------------------------------
    const char* DEVICE_CTRL_TRIGGER_LEFT            = "/in/tr/l";
    const char* DEVICE_CTRL_TRIGGER_LEFT_VALUE      = "/in/tr/l/val";
    const char* DEVICE_CTRL_TRIGGER_RIGHT           = "/in/tr/r";
    const char* DEVICE_CTRL_TRIGGER_RIGHT_VALUE     = "/in/tr/r/val";

    const char* DEVICE_CTRL_JOYSTICK_LEFT           = "/in/js/l";
    const char* DEVICE_CTRL_JOYSTICK_LEFT_VALUE     = "/in/js/l/val";
    const char* DEVICE_CTRL_JOYSTICK_LEFT_CLICK     = "/in/js/l/click";
    const char* DEVICE_CTRL_JOYSTICK_RIGHT          = "/in/js/r";
    const char* DEVICE_CTRL_JOYSTICK_RIGHT_VALUE    = "/in/js/r/val";
    const char* DEVICE_CTRL_JOYSTICK_RIGHT_CLICK    = "/in/js/r/click";

    const char* DEVICE_CTRL_GRIP_LEFT               = "/in/grip/l";
    const char* DEVICE_CTRL_GRIP_RIGHT              = "/in/grip/r";
    const char* DEVICE_CTRL_GRIP_LEFT_CLICK         = "/in/grip/l/click";
    const char* DEVICE_CTRL_GRIP_RIGHT_CLICK        = "/in/grip/r/click";

    const char* DEVICE_CTRL_HAPTIC_STATE            = "/out/hapstate";

    // -------------------------------------------------------------------------
    // Device properties
    // -------------------------------------------------------------------------
    const char* DEVICE_DOF                          = "DOF";
    const char* DEVICE_DESCRIPTION                  = "Description";

    // -------------------------------------------------------------------------
    // Cursor bitmap properties
    // -------------------------------------------------------------------------
    const char* CURSOR_HOTSPOT                      = "Hotspot";
    const char* CURSOR_MONOCHROME                   = "Monochrome";
    const char* CURSOR_SCREEN_RESOLUTION            = "Resolution";

} // namespace nsdk::ctls

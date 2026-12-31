/*
 * NimbusStream SDK — DualSense USB input report encoder
 * Namespace: nsdk::ctls::svr
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "NimbuzzDualSenseHid.h"

#include <algorithm>
#include <cmath>

namespace nsdk::ctls::svr
{
    namespace
    {
        enum : uint32_t
        {
            SEM_DPAD_UP        = 0x0001,
            SEM_DPAD_DOWN      = 0x0002,
            SEM_DPAD_LEFT      = 0x0004,
            SEM_DPAD_RIGHT     = 0x0008,
            SEM_START          = 0x0010,
            SEM_BACK           = 0x0020,
            SEM_LEFT_THUMB     = 0x0040,
            SEM_RIGHT_THUMB    = 0x0080,
            SEM_LEFT_SHOULDER  = 0x0100,
            SEM_RIGHT_SHOULDER = 0x0200,
            SEM_GUIDE          = 0x0400,
            SEM_TOUCHPAD       = 0x0800,
            SEM_A              = 0x1000,
            SEM_B              = 0x2000,
            SEM_X              = 0x4000,
            SEM_Y              = 0x8000
        };

        uint8_t ToStickByte(float value) noexcept
        {
            if (!std::isfinite(value))
                return DS5_STICK_CENTER;
            const float clamped = std::clamp(value, -1.0f, 1.0f);
            const float scaled = (clamped * 0.5f) + 0.5f;
            const int rounded = static_cast<int>(std::lround(scaled * 255.0f));
            return static_cast<uint8_t>(std::clamp(rounded, 0, 255));
        }

        uint8_t ToTriggerByte(float value) noexcept
        {
            if (!std::isfinite(value))
                return 0;
            const float clamped = std::clamp(value, 0.0f, 1.0f);
            return static_cast<uint8_t>(std::lround(clamped * 255.0f));
        }

        uint8_t ToHat(uint32_t buttons) noexcept
        {
            const bool up    = (buttons & SEM_DPAD_UP)    != 0;
            const bool down  = (buttons & SEM_DPAD_DOWN)  != 0;
            const bool left  = (buttons & SEM_DPAD_LEFT)  != 0;
            const bool right = (buttons & SEM_DPAD_RIGHT) != 0;
            if (up && right)   return DS5_HAT_NORTHEAST;
            if (up && left)    return DS5_HAT_NORTHWEST;
            if (down && right) return DS5_HAT_SOUTHEAST;
            if (down && left)  return DS5_HAT_SOUTHWEST;
            if (up)            return DS5_HAT_NORTH;
            if (down)          return DS5_HAT_SOUTH;
            if (left)          return DS5_HAT_WEST;
            if (right)         return DS5_HAT_EAST;
            return DS5_HAT_NULL;
        }
    }

    NimbuzzDualSenseHidReport EncodeNimbuzzDualSenseUsbInputReport(
        const VirtualControllerState& state,
        uint8_t reportId,
        uint8_t sequence) noexcept
    {
        NimbuzzDualSenseHidReport report{};
        report[DS5_OFF_REPORT_ID] = reportId;
        // DualSense USB Y increases downward; semantic +Y is up.
        report[DS5_OFF_LEFT_X]  = ToStickByte(state.leftX);
        report[DS5_OFF_LEFT_Y]  = ToStickByte(-state.leftY);
        report[DS5_OFF_RIGHT_X] = ToStickByte(state.rightX);
        report[DS5_OFF_RIGHT_Y] = ToStickByte(-state.rightY);
        report[DS5_OFF_L2]      = ToTriggerByte(state.leftTrigger);
        report[DS5_OFF_R2]      = ToTriggerByte(state.rightTrigger);
        report[DS5_OFF_SEQUENCE] = sequence;

        uint8_t buttons0 = ToHat(state.buttons);
        if (state.buttons & SEM_X) buttons0 |= DS5_BTN0_SQUARE;
        if (state.buttons & SEM_A) buttons0 |= DS5_BTN0_CROSS;
        if (state.buttons & SEM_B) buttons0 |= DS5_BTN0_CIRCLE;
        if (state.buttons & SEM_Y) buttons0 |= DS5_BTN0_TRIANGLE;
        report[DS5_OFF_BUTTONS0] = buttons0;

        uint8_t buttons1 = 0;
        if (state.buttons & SEM_LEFT_SHOULDER)  buttons1 |= DS5_BTN1_L1;
        if (state.buttons & SEM_RIGHT_SHOULDER) buttons1 |= DS5_BTN1_R1;
        if (state.leftTrigger > 0.03f)          buttons1 |= DS5_BTN1_L2;
        if (state.rightTrigger > 0.03f)         buttons1 |= DS5_BTN1_R2;
        if (state.buttons & SEM_BACK)           buttons1 |= DS5_BTN1_CREATE;
        if (state.buttons & SEM_START)          buttons1 |= DS5_BTN1_OPTIONS;
        if (state.buttons & SEM_LEFT_THUMB)     buttons1 |= DS5_BTN1_L3;
        if (state.buttons & SEM_RIGHT_THUMB)    buttons1 |= DS5_BTN1_R3;
        report[DS5_OFF_BUTTONS1] = buttons1;

        uint8_t buttons2 = 0;
        if (state.buttons & SEM_GUIDE) buttons2 |= DS5_BTN2_PS;
        if (state.buttons & SEM_TOUCHPAD) buttons2 |= DS5_BTN2_TOUCH;
        report[DS5_OFF_BUTTONS2] = buttons2;

        report[DS5_OFF_TOUCH0] = DS5_TOUCH_INACTIVE;
        report[DS5_OFF_TOUCH1] = DS5_TOUCH_INACTIVE;
        report[DS5_OFF_STATUS0] = DS5_STATUS_WIRED_FULL;
        return report;
    }
} // namespace nsdk::ctls::svr

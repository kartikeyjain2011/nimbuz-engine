/*
 * NimbusStream SDK — DualSense USB input report layout and encoder
 * Namespace: nsdk::ctls::svr
 *
 * Encodes semantic controller state into a USB DualSense input report so the
 * guest sees a DualSense HID device rather than a DualShock 4. Layout matches
 * nimbus-dualsense/documentation/HID.md (USB report 0x01, 64 bytes).
 *
 * Guest identity used by the Windows UMDF DualSense profile is the USB
 * DualSense VID/PID pair (054C:0CE6). Games and SDL bind on that pair; ViGEm's
 * DualShock 4 target (054C:05C4) is why a physical DualSense was showing up as
 * a PS4 controller. Serial numbers stay Nimbus-owned (NIMBUZZ-DUALSENSE-<slot>)
 * so a physical pad plugged into the VM is never opened as the injection sink.
 *
 * The guest-visible target and its report sink live in NimbuzzNativeHid.h,
 * which drives all three console HID families through one sink.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "VirtualControllerTarget.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace nsdk::ctls::svr
{
    inline constexpr uint16_t NIMBUZZ_DUALSENSE_GUEST_VID = 0x054C;
    inline constexpr uint16_t NIMBUZZ_DUALSENSE_GUEST_PID = 0x0CE6;
    inline constexpr uint16_t NIMBUZZ_DUALSENSE_NIMBUS_VID = 0x4E42;
    inline constexpr uint16_t NIMBUZZ_DUALSENSE_NIMBUS_PID = 0x1005;

    inline constexpr uint8_t NIMBUZZ_DUALSENSE_INPUT_REPORT_ID = 0x01;
    inline constexpr uint8_t NIMBUZZ_DUALSENSE_CONTROL_REPORT_ID = 0x80;
    inline constexpr size_t  NIMBUZZ_DUALSENSE_REPORT_SIZE = 64;

    using NimbuzzDualSenseHidReport =
        std::array<uint8_t, NIMBUZZ_DUALSENSE_REPORT_SIZE>;

    enum NimbuzzDualSenseHidReportOffset : size_t
    {
        DS5_OFF_REPORT_ID     = 0,
        DS5_OFF_LEFT_X        = 1,
        DS5_OFF_LEFT_Y        = 2,
        DS5_OFF_RIGHT_X       = 3,
        DS5_OFF_RIGHT_Y       = 4,
        DS5_OFF_L2            = 5,
        DS5_OFF_R2            = 6,
        DS5_OFF_SEQUENCE      = 7,
        DS5_OFF_BUTTONS0      = 8,
        DS5_OFF_BUTTONS1      = 9,
        DS5_OFF_BUTTONS2      = 10,
        DS5_OFF_BUTTONS3      = 11,
        DS5_OFF_GYRO_X        = 16,
        DS5_OFF_ACCEL_X       = 22,
        DS5_OFF_TOUCH0        = 33,
        DS5_OFF_TOUCH1        = 37,
        DS5_OFF_STATUS0       = 53
    };

    static_assert(DS5_OFF_LEFT_Y     == DS5_OFF_LEFT_X + 1);
    static_assert(DS5_OFF_RIGHT_X    == DS5_OFF_LEFT_Y + 1);
    static_assert(DS5_OFF_RIGHT_Y    == DS5_OFF_RIGHT_X + 1);
    static_assert(DS5_OFF_L2         == DS5_OFF_RIGHT_Y + 1);
    static_assert(DS5_OFF_R2         == DS5_OFF_L2 + 1);
    static_assert(DS5_OFF_SEQUENCE   == DS5_OFF_R2 + 1);
    static_assert(DS5_OFF_BUTTONS0   == DS5_OFF_SEQUENCE + 1);
    static_assert(DS5_OFF_BUTTONS1   == DS5_OFF_BUTTONS0 + 1);
    static_assert(DS5_OFF_BUTTONS2   == DS5_OFF_BUTTONS1 + 1);
    static_assert(DS5_OFF_BUTTONS3   == DS5_OFF_BUTTONS2 + 1);
    static_assert(DS5_OFF_STATUS0 + 1 <= NIMBUZZ_DUALSENSE_REPORT_SIZE);

    inline constexpr uint8_t DS5_BTN0_HAT_MASK = 0x0F;
    inline constexpr uint8_t DS5_BTN0_SQUARE   = 1u << 4;
    inline constexpr uint8_t DS5_BTN0_CROSS    = 1u << 5;
    inline constexpr uint8_t DS5_BTN0_CIRCLE   = 1u << 6;
    inline constexpr uint8_t DS5_BTN0_TRIANGLE = 1u << 7;
    inline constexpr uint8_t DS5_BTN1_L1       = 1u << 0;
    inline constexpr uint8_t DS5_BTN1_R1       = 1u << 1;
    inline constexpr uint8_t DS5_BTN1_L2       = 1u << 2;
    inline constexpr uint8_t DS5_BTN1_R2       = 1u << 3;
    inline constexpr uint8_t DS5_BTN1_CREATE   = 1u << 4;
    inline constexpr uint8_t DS5_BTN1_OPTIONS  = 1u << 5;
    inline constexpr uint8_t DS5_BTN1_L3       = 1u << 6;
    inline constexpr uint8_t DS5_BTN1_R3       = 1u << 7;
    inline constexpr uint8_t DS5_BTN2_PS       = 1u << 0;
    inline constexpr uint8_t DS5_BTN2_TOUCH    = 1u << 1;
    inline constexpr uint8_t DS5_BTN2_MUTE     = 1u << 2;
    inline constexpr uint8_t DS5_TOUCH_INACTIVE = 1u << 7;
    inline constexpr uint8_t DS5_HAT_NORTH     = 0;
    inline constexpr uint8_t DS5_HAT_NORTHEAST = 1;
    inline constexpr uint8_t DS5_HAT_EAST      = 2;
    inline constexpr uint8_t DS5_HAT_SOUTHEAST = 3;
    inline constexpr uint8_t DS5_HAT_SOUTH     = 4;
    inline constexpr uint8_t DS5_HAT_SOUTHWEST = 5;
    inline constexpr uint8_t DS5_HAT_WEST      = 6;
    inline constexpr uint8_t DS5_HAT_NORTHWEST = 7;
    inline constexpr uint8_t DS5_HAT_NULL      = 8;
    inline constexpr uint8_t DS5_STICK_CENTER  = 0x80;
    // Battery status[0]: capacity 10 (100%) in bits 3..0, charging=full (2)
    // in bits 7..4. A virtual wired pad reports full so games do not warn.
    inline constexpr uint8_t DS5_STATUS_WIRED_FULL = 0x2A;

    NimbuzzDualSenseHidReport EncodeNimbuzzDualSenseUsbInputReport(
        const VirtualControllerState& state,
        uint8_t reportId,
        uint8_t sequence) noexcept;

} // namespace nsdk::ctls::svr

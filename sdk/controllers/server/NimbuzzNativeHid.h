/*
 * NimbusStream SDK — Native Xbox / DualShock 4 / DualSense HID targets
 * Namespace: nsdk::ctls::svr
 *
 * Encodes semantic controller state into the guest HID report that matches the
 * browser source class:
 *
 *   DUALSHOCK4 — 64-byte USB DualShock 4 (guest 054C:05C4), UMDF HidProfile=2
 *   DUALSENSE  — 64-byte USB DualSense (guest 054C:0CE6), UMDF HidProfile=1
 *   XBOX360    — 16-byte Xbox-shaped HID (guest 045E:028E), UMDF HidProfile=3
 *                Used only when ViGEm cannot create an XInput Xbox 360 device.
 *
 * Serial numbers stay Nimbus-owned (NIMBUZZ-XBOX|DS4|DUALSENSE-<slot>) so a
 * physical pad plugged into the guest is never opened as the injection sink.
 * ViGEm remains a same-profile fallback when the matching UMDF device is
 * missing (XInput Xbox 360, ViGEm DS4). DualSense has no ViGEm target.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "NimbuzzDualSenseHid.h"
#include "NimbuzzGenericHid.h"
#include "VirtualControllerTarget.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace nsdk::ctls::svr
{
    inline constexpr uint16_t NIMBUZZ_XBOX_HID_GUEST_VID = 0x045E;
    inline constexpr uint16_t NIMBUZZ_XBOX_HID_GUEST_PID = 0x028E;
    inline constexpr uint16_t NIMBUZZ_DS4_HID_GUEST_VID = 0x054C;
    inline constexpr uint16_t NIMBUZZ_DS4_HID_GUEST_PID = 0x05C4;

    inline constexpr uint8_t NIMBUZZ_DS4_INPUT_REPORT_ID = 0x01;
    inline constexpr uint8_t NIMBUZZ_DS4_CONTROL_REPORT_ID = 0x80;
    inline constexpr size_t  NIMBUZZ_DS4_REPORT_SIZE = 64;

    using NimbuzzDualShock4HidReport = std::array<uint8_t, NIMBUZZ_DS4_REPORT_SIZE>;
    using NimbuzzXboxHidReport = NimbuzzGenericHidReport;

    enum NimbuzzDualShock4HidReportOffset : size_t
    {
        DS4_OFF_REPORT_ID  = 0,
        DS4_OFF_LEFT_X     = 1,
        DS4_OFF_LEFT_Y     = 2,
        DS4_OFF_RIGHT_X    = 3,
        DS4_OFF_RIGHT_Y    = 4,
        DS4_OFF_BUTTONS0   = 5,
        DS4_OFF_BUTTONS1   = 6,
        DS4_OFF_BUTTONS2   = 7,
        DS4_OFF_L2         = 8,
        DS4_OFF_R2         = 9
    };

    static_assert(DS4_OFF_LEFT_Y    == DS4_OFF_LEFT_X + 1);
    static_assert(DS4_OFF_RIGHT_X   == DS4_OFF_LEFT_Y + 1);
    static_assert(DS4_OFF_RIGHT_Y   == DS4_OFF_RIGHT_X + 1);
    static_assert(DS4_OFF_BUTTONS0  == DS4_OFF_RIGHT_Y + 1);
    static_assert(DS4_OFF_BUTTONS1  == DS4_OFF_BUTTONS0 + 1);
    static_assert(DS4_OFF_BUTTONS2  == DS4_OFF_BUTTONS1 + 1);
    static_assert(DS4_OFF_L2        == DS4_OFF_BUTTONS2 + 1);
    static_assert(DS4_OFF_R2        == DS4_OFF_L2 + 1);
    static_assert(DS4_OFF_R2 + 1    <= NIMBUZZ_DS4_REPORT_SIZE);

    inline constexpr uint8_t DS4_BTN0_HAT_MASK = 0x0F;
    inline constexpr uint8_t DS4_BTN0_SQUARE   = 1u << 4;
    inline constexpr uint8_t DS4_BTN0_CROSS    = 1u << 5;
    inline constexpr uint8_t DS4_BTN0_CIRCLE   = 1u << 6;
    inline constexpr uint8_t DS4_BTN0_TRIANGLE = 1u << 7;
    inline constexpr uint8_t DS4_BTN1_L1       = 1u << 0;
    inline constexpr uint8_t DS4_BTN1_R1       = 1u << 1;
    inline constexpr uint8_t DS4_BTN1_L2       = 1u << 2;
    inline constexpr uint8_t DS4_BTN1_R2       = 1u << 3;
    inline constexpr uint8_t DS4_BTN1_SHARE    = 1u << 4;
    inline constexpr uint8_t DS4_BTN1_OPTIONS  = 1u << 5;
    inline constexpr uint8_t DS4_BTN1_L3       = 1u << 6;
    inline constexpr uint8_t DS4_BTN1_R3       = 1u << 7;
    inline constexpr uint8_t DS4_BTN2_PS       = 1u << 0;
    inline constexpr uint8_t DS4_BTN2_TOUCH    = 1u << 1;
    inline constexpr uint8_t DS4_HAT_NORTH     = 0;
    inline constexpr uint8_t DS4_HAT_NORTHEAST = 1;
    inline constexpr uint8_t DS4_HAT_EAST      = 2;
    inline constexpr uint8_t DS4_HAT_SOUTHEAST = 3;
    inline constexpr uint8_t DS4_HAT_SOUTH     = 4;
    inline constexpr uint8_t DS4_HAT_SOUTHWEST = 5;
    inline constexpr uint8_t DS4_HAT_WEST      = 6;
    inline constexpr uint8_t DS4_HAT_NORTHWEST = 7;
    inline constexpr uint8_t DS4_HAT_NULL      = 8;
    inline constexpr uint8_t DS4_STICK_CENTER  = 0x80;

    NimbuzzDualShock4HidReport EncodeNimbuzzDualShock4UsbInputReport(
        const VirtualControllerState& state,
        uint8_t reportId,
        uint8_t counter) noexcept;

    NimbuzzXboxHidReport EncodeNimbuzzXboxHidStateReport(
        const VirtualControllerState& state,
        uint8_t reportId) noexcept;

    inline constexpr bool IsNativeHidTargetProfile(
        ControllerTargetProfile profile) noexcept
    {
        return profile == ControllerTargetProfile::XBOX360 ||
               profile == ControllerTargetProfile::DUALSHOCK4 ||
               profile == ControllerTargetProfile::DUALSENSE;
    }

    class INimbuzzNativeHidReportSink
    {
    public:
        virtual ~INimbuzzNativeHidReportSink() = default;

        virtual bool OpenGamepadSlot(
            ControllerTargetProfile profile,
            uint8_t slot) noexcept = 0;
        virtual void CloseGamepadSlot(
            ControllerTargetProfile profile,
            uint8_t slot) noexcept = 0;
        virtual bool SubmitStateReport(
            ControllerTargetProfile profile,
            uint8_t slot,
            const uint8_t* report,
            size_t size) noexcept = 0;
    };

    class NimbuzzNativeHidTarget final : public IVirtualControllerTarget
    {
    public:
        NimbuzzNativeHidTarget(
            INimbuzzNativeHidReportSink& sink,
            ControllerTargetProfile profile,
            uint8_t slot) noexcept;
        ~NimbuzzNativeHidTarget() override;

        ControllerTargetProfile GetProfile() const noexcept override;
        bool IsReady() const noexcept override;
        void ApplyState(const VirtualControllerState& state) noexcept override;
        void Neutralize() noexcept override;

    private:
        INimbuzzNativeHidReportSink* m_sink = nullptr;
        ControllerTargetProfile m_profile = ControllerTargetProfile::NONE;
        uint8_t m_slot = 0;
        uint8_t m_sequence = 0;
        bool m_open = false;
        bool m_faulted = false;
    };

    class NimbuzzNativeHidTargetFactory final : public IVirtualControllerTargetFactory
    {
    public:
        enum class Scope
        {
            PlayStation, // DualShock 4 + DualSense, preferred over ViGEm
            Xbox         // Xbox HID fallback after ViGEm XInput
        };

        explicit NimbuzzNativeHidTargetFactory(Scope scope) noexcept;

        static void SetReportSink(INimbuzzNativeHidReportSink* sink) noexcept;
        static INimbuzzNativeHidReportSink* GetReportSink() noexcept;

        bool SupportsProfile(ControllerTargetProfile profile) const noexcept override;
        std::unique_ptr<IVirtualControllerTarget> Create(
            ControllerTargetProfile profile,
            int8_t slot) override;

    private:
        Scope m_scope = Scope::PlayStation;
    };

} // namespace nsdk::ctls::svr

/*
 * NimbusStream SDK — Nimbuzz generic HID game pad target
 * Namespace: nsdk::ctls::svr
 *
 * The guest-visible device behind ControllerTargetProfile::GENERIC_HID: a
 * NimbusPlay generic HID game pad published by the Nimbuzz UMDF driver, one
 * virtual pad per player slot. It carries a NimbusPlay vendor identity and is
 * NOT a virtual Xbox, DualShock 4, or DualSense controller; no Sony or
 * Microsoft vendor id, product id, or device name is used anywhere here.
 *
 * This header owns the semantic-state -> report translation only. The transport
 * that hands a report to the driver is an interface, because the driver package
 * owns that contract and is neither signed nor installed yet. Until a sink is
 * installed the provider fails closed and the lease manager answers
 * REJECTED_PROVIDER_UNAVAILABLE.
 *
 * Identity, report ids, and wire layout mirror the driver's own HID contract
 * (drivers/NimbusGamepadUm/NimbusGamepadHid.h) rather than including it: that
 * header is user-mode Windows/UMDF and this translation stays platform-neutral.
 * The two must be changed together or the guest reads corrupted axes.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "VirtualControllerTarget.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace nsdk::ctls::svr
{
    // Organization-owned device identity. Deliberately not a USB-IF vendor of
    // any console manufacturer: a guest must be able to tell this pad apart
    // from a first-party controller.
    inline constexpr uint16_t NIMBUZZ_GENERIC_HID_VENDOR_ID  = 0x4E42;
    inline constexpr uint16_t NIMBUZZ_GENERIC_HID_PRODUCT_ID = 0x1001;
    inline constexpr uint16_t NIMBUZZ_GENERIC_HID_VERSION    = 0x0100;

    // Report 1 is what the pad publishes to the guest. Report 2 is the
    // vendor-defined output report the host writes to publish new state: a HID
    // minidriver cannot expose custom IOCTLs, so this is the supported channel.
    // It sits in its own top-level collection, which is what lets the driver
    // package restrict who may write it.
    // Both carry the identical 15-byte state payload after the id byte.
    inline constexpr uint8_t NIMBUZZ_GENERIC_HID_INPUT_REPORT_ID   = 0x01;
    inline constexpr uint8_t NIMBUZZ_GENERIC_HID_CONTROL_REPORT_ID = 0x02;
    inline constexpr size_t  NIMBUZZ_GENERIC_HID_REPORT_SIZE = 16;

    using NimbuzzGenericHidReport =
        std::array<uint8_t, NIMBUZZ_GENERIC_HID_REPORT_SIZE>;

    // Fixed 16-byte report, every field byte aligned. hidclass rejects a report
    // whose length disagrees with the descriptor, so these offsets and the
    // driver's report descriptor are one contract.
    //
    // The multi-byte fields are little-endian by definition of that contract,
    // not by accident of the compiler: the driver overlays these same wire
    // bytes with a struct of native SHORT fields, which agrees only because
    // both ends run on x86-64 Windows. A port to a big-endian host must keep
    // writing them explicitly little-endian, as WriteU16LE does, or all four
    // axes scramble while every length check still passes.
    //
    //   0      report id
    //   1      buttons 1..8   (south, east, west, north, LB, RB, view, menu)
    //   2      buttons 9..11  (L3, R3, guide) in bits 0..2, bits 3..7 constant 0
    //   3      hat switch, 0..7 = N..NW, 8 = null, bits 4..7 constant 0
    //   4..5   left stick X,  i16 LE, Generic Desktop X
    //   6..7   left stick Y,  i16 LE, Generic Desktop Y
    //   8..9   right stick X, i16 LE, Generic Desktop Z
    //   10..11 right stick Y, i16 LE, Generic Desktop Rz
    //   12     left trigger,  u8, Simulation Controls Brake
    //   13     right trigger, u8, Simulation Controls Accelerator
    //   14..15 constant padding, must be zero
    enum NimbuzzGenericHidReportOffset : size_t
    {
        NIMBUZZ_HID_OFF_REPORT_ID     = 0,
        NIMBUZZ_HID_OFF_BUTTONS       = 1,
        NIMBUZZ_HID_OFF_HAT           = 3,
        NIMBUZZ_HID_OFF_LEFT_X        = 4,
        NIMBUZZ_HID_OFF_LEFT_Y        = 6,
        NIMBUZZ_HID_OFF_RIGHT_X       = 8,
        NIMBUZZ_HID_OFF_RIGHT_Y       = 10,
        NIMBUZZ_HID_OFF_LEFT_TRIGGER  = 12,
        NIMBUZZ_HID_OFF_RIGHT_TRIGGER = 13,
        NIMBUZZ_HID_OFF_RESERVED      = 14
    };

    // Every offset is derived from the previous field's width and the last one
    // closes the report, so moving or resizing a field is a build error instead
    // of an unchecked std::array::operator[] write at a stale offset. The
    // driver's own C_ASSERTs pin the same numbers from the struct side.
    static_assert(NIMBUZZ_HID_OFF_BUTTONS       == NIMBUZZ_HID_OFF_REPORT_ID     + 1);
    static_assert(NIMBUZZ_HID_OFF_HAT           == NIMBUZZ_HID_OFF_BUTTONS       + 2);
    static_assert(NIMBUZZ_HID_OFF_LEFT_X        == NIMBUZZ_HID_OFF_HAT           + 1);
    static_assert(NIMBUZZ_HID_OFF_LEFT_Y        == NIMBUZZ_HID_OFF_LEFT_X        + 2);
    static_assert(NIMBUZZ_HID_OFF_RIGHT_X       == NIMBUZZ_HID_OFF_LEFT_Y        + 2);
    static_assert(NIMBUZZ_HID_OFF_RIGHT_Y       == NIMBUZZ_HID_OFF_RIGHT_X       + 2);
    static_assert(NIMBUZZ_HID_OFF_LEFT_TRIGGER  == NIMBUZZ_HID_OFF_RIGHT_Y       + 2);
    static_assert(NIMBUZZ_HID_OFF_RIGHT_TRIGGER == NIMBUZZ_HID_OFF_LEFT_TRIGGER  + 1);
    static_assert(NIMBUZZ_HID_OFF_RESERVED      == NIMBUZZ_HID_OFF_RIGHT_TRIGGER + 1);
    static_assert(NIMBUZZ_HID_OFF_RESERVED + 2  == NIMBUZZ_GENERIC_HID_REPORT_SIZE);

    // AXIS_MIN is the descriptor's declared logical minimum, which the encoder
    // never emits: a symmetric -AXIS_MAX..AXIS_MAX is sent instead so a centered
    // stick is exactly zero, matching the existing X360 scaling. The cost is one
    // LSB at full negative deflection, and it is deliberate — clamping to
    // AXIS_MIN would move the guest's zero point off centre.
    inline constexpr int32_t NIMBUZZ_GENERIC_HID_AXIS_MIN    = -32768;
    inline constexpr int32_t NIMBUZZ_GENERIC_HID_AXIS_MAX    = 32767;
    inline constexpr int32_t NIMBUZZ_GENERIC_HID_TRIGGER_MAX = 255;

    // Nothing the encoder can emit falls outside the declared logical range.
    static_assert(-NIMBUZZ_GENERIC_HID_AXIS_MAX >= NIMBUZZ_GENERIC_HID_AXIS_MIN);

    // Eleven buttons, HID Button usages 1..11. Bits 0..7 are the byte at
    // NIMBUZZ_HID_OFF_BUTTONS and bits 8..10 the byte after it, so this mask is
    // written little-endian. The names are positional on purpose: this pad has
    // no console-specific glyphs and claims no vendor's button labels.
    enum NimbuzzGenericHidButton : uint16_t
    {
        NIMBUZZ_HID_BTN_SOUTH          = 1u << 0,   // button 1
        NIMBUZZ_HID_BTN_EAST           = 1u << 1,   // button 2
        NIMBUZZ_HID_BTN_WEST           = 1u << 2,   // button 3
        NIMBUZZ_HID_BTN_NORTH          = 1u << 3,   // button 4
        NIMBUZZ_HID_BTN_LEFT_SHOULDER  = 1u << 4,   // button 5
        NIMBUZZ_HID_BTN_RIGHT_SHOULDER = 1u << 5,   // button 6
        NIMBUZZ_HID_BTN_VIEW           = 1u << 6,   // button 7
        NIMBUZZ_HID_BTN_MENU           = 1u << 7,   // button 8
        NIMBUZZ_HID_BTN_LEFT_STICK     = 1u << 8,   // button 9
        NIMBUZZ_HID_BTN_RIGHT_STICK    = 1u << 9,   // button 10
        NIMBUZZ_HID_BTN_GUIDE          = 1u << 10   // button 11
    };

    enum NimbuzzGenericHidHat : uint8_t
    {
        NIMBUZZ_HID_HAT_NORTH     = 0,
        NIMBUZZ_HID_HAT_NORTHEAST = 1,
        NIMBUZZ_HID_HAT_EAST      = 2,
        NIMBUZZ_HID_HAT_SOUTHEAST = 3,
        NIMBUZZ_HID_HAT_SOUTH     = 4,
        NIMBUZZ_HID_HAT_SOUTHWEST = 5,
        NIMBUZZ_HID_HAT_WEST      = 6,
        NIMBUZZ_HID_HAT_NORTHWEST = 7,
        NIMBUZZ_HID_HAT_NULL      = 8
    };

    NimbuzzGenericHidReport EncodeNimbuzzGenericHidStateReport(
        const VirtualControllerState& state,
        uint8_t reportId) noexcept;

    // Carries encoded state reports to the guest device. The signed driver
    // package implements this; the SDK never opens a device handle and never
    // assumes a transport for a driver it does not own. One slot is one pad.
    //
    // SubmitStateReport must hand the buffer to the device as a HID *output*
    // report — HidD_SetOutputReport, report id in byte 0, all 16 bytes — and it
    // must open the device's vendor-defined control collection (&Col02), not the
    // game pad collection. The game pad collection declares input items only, so
    // a write there fails whatever the bytes look like. Report 2 lives in a
    // separate collection so the INF can restrict it to LocalSystem; the game
    // pad collection is opened in shared mode by Windows and cannot be secured.
    // It is an output rather than a feature report because the host only writes
    // it, and a feature report would also expose the state for reading.
    class INimbuzzGenericHidReportSink
    {
    public:
        virtual ~INimbuzzGenericHidReportSink() = default;

        virtual bool OpenGamepadSlot(uint8_t slot) noexcept = 0;
        virtual void CloseGamepadSlot(uint8_t slot) noexcept = 0;
        virtual bool SubmitStateReport(
            uint8_t slot,
            const NimbuzzGenericHidReport& report) noexcept = 0;
    };

    class NimbuzzGenericHidTarget final : public IVirtualControllerTarget
    {
    public:
        NimbuzzGenericHidTarget(
            INimbuzzGenericHidReportSink& sink,
            uint8_t slot) noexcept;
        ~NimbuzzGenericHidTarget() override;

        ControllerTargetProfile GetProfile() const noexcept override;
        bool IsReady() const noexcept override;
        void ApplyState(const VirtualControllerState& state) noexcept override;
        void Neutralize() noexcept override;

    private:
        INimbuzzGenericHidReportSink* m_sink = nullptr;
        uint8_t m_slot = 0;
        bool m_open = false;
        bool m_faulted = false;
    };

    class NimbuzzGenericHidTargetFactory final : public IVirtualControllerTargetFactory
    {
    public:
        // Installed by the driver package once the guest device exists. There
        // is no default sink, so a build that registers this provider before
        // the driver ships still cannot create a target.
        static void SetReportSink(INimbuzzGenericHidReportSink* sink) noexcept;
        static INimbuzzGenericHidReportSink* GetReportSink() noexcept;

        bool SupportsProfile(ControllerTargetProfile profile) const noexcept override;
        std::unique_ptr<IVirtualControllerTarget> Create(
            ControllerTargetProfile profile,
            int8_t slot) override;
    };

} // namespace nsdk::ctls::svr

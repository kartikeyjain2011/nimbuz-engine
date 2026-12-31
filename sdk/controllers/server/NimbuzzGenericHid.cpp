/*
 * NimbusStream SDK — Nimbuzz generic HID game pad target implementation
 * Namespace: nsdk::ctls::svr
 *
 * Semantic controller state in, fixed 16-byte HID input report out. This
 * translation is platform-neutral and holds no device handle, so it compiles
 * and is checkable on every host regardless of the driver's availability.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "NimbuzzGenericHid.h"

#include "ControllerAttachment.h"

#include <algorithm>
#include <atomic>
#include <cmath>

namespace nsdk::ctls::svr
{
    namespace
    {
        // Mirror of GamepadButton in GameControllerSvr.cpp — the XInput-shaped
        // bitmask carried by VirtualControllerState::buttons.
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
            SEM_A              = 0x1000,
            SEM_B              = 0x2000,
            SEM_X              = 0x4000,
            SEM_Y              = 0x8000
        };

        std::atomic<INimbuzzGenericHidReportSink*> g_reportSink{nullptr};

        void WriteU16LE(uint8_t* data, uint16_t value) noexcept
        {
            data[0] = static_cast<uint8_t>(value & 0xffu);
            data[1] = static_cast<uint8_t>((value >> 8u) & 0xffu);
        }

        int16_t ToStickAxis(float value) noexcept
        {
            // The lease manager rejects non-finite input, so this only guards
            // an in-process caller that bypassed it.
            if (!std::isfinite(value))
                return 0;
            const float clamped = std::clamp(value, -1.0f, 1.0f);
            return static_cast<int16_t>(
                std::lround(clamped * static_cast<float>(NIMBUZZ_GENERIC_HID_AXIS_MAX)));
        }

        uint8_t ToTriggerAxis(float value) noexcept
        {
            if (!std::isfinite(value))
                return 0;
            const float clamped = std::clamp(value, 0.0f, 1.0f);
            return static_cast<uint8_t>(
                std::lround(clamped * static_cast<float>(NIMBUZZ_GENERIC_HID_TRIGGER_MAX)));
        }

        uint16_t ToButtonBits(uint32_t buttons) noexcept
        {
            uint16_t bits = 0;
            if (buttons & SEM_A)              bits |= NIMBUZZ_HID_BTN_SOUTH;
            if (buttons & SEM_B)              bits |= NIMBUZZ_HID_BTN_EAST;
            if (buttons & SEM_X)              bits |= NIMBUZZ_HID_BTN_WEST;
            if (buttons & SEM_Y)              bits |= NIMBUZZ_HID_BTN_NORTH;
            if (buttons & SEM_LEFT_SHOULDER)  bits |= NIMBUZZ_HID_BTN_LEFT_SHOULDER;
            if (buttons & SEM_RIGHT_SHOULDER) bits |= NIMBUZZ_HID_BTN_RIGHT_SHOULDER;
            if (buttons & SEM_BACK)           bits |= NIMBUZZ_HID_BTN_VIEW;
            if (buttons & SEM_START)          bits |= NIMBUZZ_HID_BTN_MENU;
            if (buttons & SEM_LEFT_THUMB)     bits |= NIMBUZZ_HID_BTN_LEFT_STICK;
            if (buttons & SEM_RIGHT_THUMB)    bits |= NIMBUZZ_HID_BTN_RIGHT_STICK;
            if (buttons & SEM_GUIDE)          bits |= NIMBUZZ_HID_BTN_GUIDE;
            return bits;
        }

        NimbuzzGenericHidHat ToHatSwitch(uint32_t buttons) noexcept
        {
            const bool up    = (buttons & SEM_DPAD_UP)    != 0;
            const bool down  = (buttons & SEM_DPAD_DOWN)  != 0;
            const bool left  = (buttons & SEM_DPAD_LEFT)  != 0;
            const bool right = (buttons & SEM_DPAD_RIGHT) != 0;

            // A hat switch has no diagonal-plus-opposite state, so an
            // impossible pair collapses to the single axis that remains.
            if (up && right)   return NIMBUZZ_HID_HAT_NORTHEAST;
            if (up && left)    return NIMBUZZ_HID_HAT_NORTHWEST;
            if (down && right) return NIMBUZZ_HID_HAT_SOUTHEAST;
            if (down && left)  return NIMBUZZ_HID_HAT_SOUTHWEST;
            if (up)            return NIMBUZZ_HID_HAT_NORTH;
            if (down)          return NIMBUZZ_HID_HAT_SOUTH;
            if (left)          return NIMBUZZ_HID_HAT_WEST;
            if (right)         return NIMBUZZ_HID_HAT_EAST;
            return NIMBUZZ_HID_HAT_NULL;
        }
    }

    NimbuzzGenericHidReport EncodeNimbuzzGenericHidStateReport(
        const VirtualControllerState& state,
        uint8_t reportId) noexcept
    {
        // Value initialisation also supplies the constant padding the report
        // descriptor requires in the button, hat, and trailing reserved bytes.
        NimbuzzGenericHidReport report{};
        report[NIMBUZZ_HID_OFF_REPORT_ID] = reportId;
        WriteU16LE(&report[NIMBUZZ_HID_OFF_BUTTONS], ToButtonBits(state.buttons));
        report[NIMBUZZ_HID_OFF_HAT] =
            static_cast<uint8_t>(ToHatSwitch(state.buttons));

        // The SDK's stick convention is +Y up; the HID usage tables have +Y
        // down, so the vertical axes are negated exactly once, here.
        WriteU16LE(&report[NIMBUZZ_HID_OFF_LEFT_X],
                   static_cast<uint16_t>(ToStickAxis(state.leftX)));
        WriteU16LE(&report[NIMBUZZ_HID_OFF_LEFT_Y],
                   static_cast<uint16_t>(ToStickAxis(-state.leftY)));
        WriteU16LE(&report[NIMBUZZ_HID_OFF_RIGHT_X],
                   static_cast<uint16_t>(ToStickAxis(state.rightX)));
        WriteU16LE(&report[NIMBUZZ_HID_OFF_RIGHT_Y],
                   static_cast<uint16_t>(ToStickAxis(-state.rightY)));

        report[NIMBUZZ_HID_OFF_LEFT_TRIGGER] = ToTriggerAxis(state.leftTrigger);
        report[NIMBUZZ_HID_OFF_RIGHT_TRIGGER] = ToTriggerAxis(state.rightTrigger);
        return report;
    }

    NimbuzzGenericHidTarget::NimbuzzGenericHidTarget(
        INimbuzzGenericHidReportSink& sink,
        uint8_t slot) noexcept
        : m_sink(&sink)
        , m_slot(slot)
        , m_open(sink.OpenGamepadSlot(slot))
    {
    }

    NimbuzzGenericHidTarget::~NimbuzzGenericHidTarget()
    {
        if (!m_open)
            return;
        // Release every asserted control before the pad disappears, so a
        // dropped session cannot leave a held stick or trigger in the game.
        m_sink->SubmitStateReport(
            m_slot,
            EncodeNimbuzzGenericHidStateReport(
                VirtualControllerState{}, NIMBUZZ_GENERIC_HID_CONTROL_REPORT_ID));
        m_sink->CloseGamepadSlot(m_slot);
        m_open = false;
    }

    ControllerTargetProfile NimbuzzGenericHidTarget::GetProfile() const noexcept
    {
        return ControllerTargetProfile::GENERIC_HID;
    }

    bool NimbuzzGenericHidTarget::IsReady() const noexcept
    {
        return m_open && !m_faulted;
    }

    void NimbuzzGenericHidTarget::ApplyState(
        const VirtualControllerState& state) noexcept
    {
        if (!IsReady())
            return;
        // State travels down as the vendor-defined control report; the driver
        // republishes it to the guest as input report 1.
        if (!m_sink->SubmitStateReport(
                m_slot,
                EncodeNimbuzzGenericHidStateReport(
                    state, NIMBUZZ_GENERIC_HID_CONTROL_REPORT_ID)))
        {
            m_faulted = true;
        }
    }

    void NimbuzzGenericHidTarget::Neutralize() noexcept
    {
        ApplyState(VirtualControllerState{});
    }

    void NimbuzzGenericHidTargetFactory::SetReportSink(
        INimbuzzGenericHidReportSink* sink) noexcept
    {
        g_reportSink.store(sink, std::memory_order_release);
    }

    INimbuzzGenericHidReportSink* NimbuzzGenericHidTargetFactory::GetReportSink() noexcept
    {
        return g_reportSink.load(std::memory_order_acquire);
    }

    bool NimbuzzGenericHidTargetFactory::SupportsProfile(
        ControllerTargetProfile profile) const noexcept
    {
        return profile == ControllerTargetProfile::GENERIC_HID;
    }

    std::unique_ptr<IVirtualControllerTarget> NimbuzzGenericHidTargetFactory::Create(
        ControllerTargetProfile profile,
        int8_t slot)
    {
        if (profile != ControllerTargetProfile::GENERIC_HID ||
            slot < 0 || slot >= static_cast<int8_t>(MAX_GAMEPAD_SLOTS))
        {
            return nullptr;
        }

        INimbuzzGenericHidReportSink* sink = GetReportSink();
        if (!sink)
            return nullptr;

        const uint8_t gamepadSlot = static_cast<uint8_t>(slot);
        try
        {
            auto target =
                std::make_unique<NimbuzzGenericHidTarget>(*sink, gamepadSlot);
            if (!target->IsReady())
                return nullptr;  // the sink refused the slot; nothing is held
            // A HID device reports nothing until its first report, so publish a
            // neutral one before the guest can read an undefined axis.
            target->Neutralize();
            return target;
        }
        catch (...)
        {
            // Allocation failed before any slot was opened; nothing to release.
            return nullptr;
        }
    }

} // namespace nsdk::ctls::svr

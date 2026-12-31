/*
 * NimbusStream SDK — Native Xbox / DualShock 4 / DualSense HID encoders
 * Namespace: nsdk::ctls::svr
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "NimbuzzNativeHid.h"

#include "ControllerAttachment.h"

#include <algorithm>
#include <atomic>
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

        std::atomic<INimbuzzNativeHidReportSink*> g_reportSink{nullptr};

        uint8_t ToStickByte(float value) noexcept
        {
            if (!std::isfinite(value))
                return DS4_STICK_CENTER;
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
            if (up && right)   return DS4_HAT_NORTHEAST;
            if (up && left)    return DS4_HAT_NORTHWEST;
            if (down && right) return DS4_HAT_SOUTHEAST;
            if (down && left)  return DS4_HAT_SOUTHWEST;
            if (up)            return DS4_HAT_NORTH;
            if (down)          return DS4_HAT_SOUTH;
            if (left)          return DS4_HAT_WEST;
            if (right)         return DS4_HAT_EAST;
            return DS4_HAT_NULL;
        }

        uint8_t ControlReportId(ControllerTargetProfile profile) noexcept
        {
            return profile == ControllerTargetProfile::XBOX360
                ? NIMBUZZ_GENERIC_HID_CONTROL_REPORT_ID
                : NIMBUZZ_DUALSENSE_CONTROL_REPORT_ID;
        }

        bool SubmitEncodedState(
            INimbuzzNativeHidReportSink& sink,
            ControllerTargetProfile profile,
            uint8_t slot,
            const VirtualControllerState& state,
            uint8_t sequence) noexcept
        {
            const uint8_t reportId = ControlReportId(profile);
            if (profile == ControllerTargetProfile::XBOX360)
            {
                const NimbuzzXboxHidReport report =
                    EncodeNimbuzzXboxHidStateReport(state, reportId);
                return sink.SubmitStateReport(
                    profile, slot, report.data(), report.size());
            }
            if (profile == ControllerTargetProfile::DUALSHOCK4)
            {
                const NimbuzzDualShock4HidReport report =
                    EncodeNimbuzzDualShock4UsbInputReport(state, reportId, sequence);
                return sink.SubmitStateReport(
                    profile, slot, report.data(), report.size());
            }
            const NimbuzzDualSenseHidReport report =
                EncodeNimbuzzDualSenseUsbInputReport(state, reportId, sequence);
            return sink.SubmitStateReport(
                profile, slot, report.data(), report.size());
        }
    }

    NimbuzzDualShock4HidReport EncodeNimbuzzDualShock4UsbInputReport(
        const VirtualControllerState& state,
        uint8_t reportId,
        uint8_t counter) noexcept
    {
        NimbuzzDualShock4HidReport report{};
        report[DS4_OFF_REPORT_ID] = reportId;
        report[DS4_OFF_LEFT_X]  = ToStickByte(state.leftX);
        report[DS4_OFF_LEFT_Y]  = ToStickByte(-state.leftY);
        report[DS4_OFF_RIGHT_X] = ToStickByte(state.rightX);
        report[DS4_OFF_RIGHT_Y] = ToStickByte(-state.rightY);

        uint8_t buttons0 = ToHat(state.buttons);
        if (state.buttons & SEM_X) buttons0 |= DS4_BTN0_SQUARE;
        if (state.buttons & SEM_A) buttons0 |= DS4_BTN0_CROSS;
        if (state.buttons & SEM_B) buttons0 |= DS4_BTN0_CIRCLE;
        if (state.buttons & SEM_Y) buttons0 |= DS4_BTN0_TRIANGLE;
        report[DS4_OFF_BUTTONS0] = buttons0;

        uint8_t buttons1 = 0;
        if (state.buttons & SEM_LEFT_SHOULDER)  buttons1 |= DS4_BTN1_L1;
        if (state.buttons & SEM_RIGHT_SHOULDER) buttons1 |= DS4_BTN1_R1;
        if (state.leftTrigger > 0.03f)          buttons1 |= DS4_BTN1_L2;
        if (state.rightTrigger > 0.03f)         buttons1 |= DS4_BTN1_R2;
        if (state.buttons & SEM_BACK)           buttons1 |= DS4_BTN1_SHARE;
        if (state.buttons & SEM_START)          buttons1 |= DS4_BTN1_OPTIONS;
        if (state.buttons & SEM_LEFT_THUMB)     buttons1 |= DS4_BTN1_L3;
        if (state.buttons & SEM_RIGHT_THUMB)    buttons1 |= DS4_BTN1_R3;
        report[DS4_OFF_BUTTONS1] = buttons1;

        uint8_t buttons2 = static_cast<uint8_t>((counter & 0x3Fu) << 2);
        if (state.buttons & SEM_GUIDE) buttons2 |= DS4_BTN2_PS;
        if (state.buttons & SEM_TOUCHPAD) buttons2 |= DS4_BTN2_TOUCH;
        report[DS4_OFF_BUTTONS2] = buttons2;
        report[DS4_OFF_L2] = ToTriggerByte(state.leftTrigger);
        report[DS4_OFF_R2] = ToTriggerByte(state.rightTrigger);
        return report;
    }

    NimbuzzXboxHidReport EncodeNimbuzzXboxHidStateReport(
        const VirtualControllerState& state,
        uint8_t reportId) noexcept
    {
        return EncodeNimbuzzGenericHidStateReport(state, reportId);
    }

    NimbuzzNativeHidTarget::NimbuzzNativeHidTarget(
        INimbuzzNativeHidReportSink& sink,
        ControllerTargetProfile profile,
        uint8_t slot) noexcept
        : m_sink(&sink)
        , m_profile(profile)
        , m_slot(slot)
        , m_open(sink.OpenGamepadSlot(profile, slot))
    {
    }

    NimbuzzNativeHidTarget::~NimbuzzNativeHidTarget()
    {
        if (!m_open)
            return;
        SubmitEncodedState(
            *m_sink, m_profile, m_slot, VirtualControllerState{}, m_sequence);
        m_sink->CloseGamepadSlot(m_profile, m_slot);
        m_open = false;
    }

    ControllerTargetProfile NimbuzzNativeHidTarget::GetProfile() const noexcept
    {
        return m_profile;
    }

    bool NimbuzzNativeHidTarget::IsReady() const noexcept
    {
        return m_open && !m_faulted;
    }

    void NimbuzzNativeHidTarget::ApplyState(
        const VirtualControllerState& state) noexcept
    {
        if (!IsReady())
            return;
        m_sequence = static_cast<uint8_t>(m_sequence + 1u);
        if (!SubmitEncodedState(*m_sink, m_profile, m_slot, state, m_sequence))
            m_faulted = true;
    }

    void NimbuzzNativeHidTarget::Neutralize() noexcept
    {
        ApplyState(VirtualControllerState{});
    }

    void NimbuzzNativeHidTargetFactory::SetReportSink(
        INimbuzzNativeHidReportSink* sink) noexcept
    {
        g_reportSink.store(sink, std::memory_order_release);
    }

    INimbuzzNativeHidReportSink* NimbuzzNativeHidTargetFactory::GetReportSink() noexcept
    {
        return g_reportSink.load(std::memory_order_acquire);
    }

    NimbuzzNativeHidTargetFactory::NimbuzzNativeHidTargetFactory(Scope scope) noexcept
        : m_scope(scope)
    {
    }

    bool NimbuzzNativeHidTargetFactory::SupportsProfile(
        ControllerTargetProfile profile) const noexcept
    {
        if (GetReportSink() == nullptr)
            return false;
        if (m_scope == Scope::Xbox)
            return profile == ControllerTargetProfile::XBOX360;
        return profile == ControllerTargetProfile::DUALSHOCK4 ||
               profile == ControllerTargetProfile::DUALSENSE;
    }

    std::unique_ptr<IVirtualControllerTarget> NimbuzzNativeHidTargetFactory::Create(
        ControllerTargetProfile profile,
        int8_t slot)
    {
        if (!SupportsProfile(profile) ||
            slot < 0 || slot >= static_cast<int8_t>(MAX_GAMEPAD_SLOTS))
        {
            return nullptr;
        }

        INimbuzzNativeHidReportSink* sink = GetReportSink();
        if (!sink)
            return nullptr;

        const uint8_t gamepadSlot = static_cast<uint8_t>(slot);
        try
        {
            auto target = std::make_unique<NimbuzzNativeHidTarget>(
                *sink, profile, gamepadSlot);
            if (!target->IsReady())
                return nullptr;
            target->Neutralize();
            return target;
        }
        catch (...)
        {
            return nullptr;
        }
    }

} // namespace nsdk::ctls::svr

/*
 * NimbusStream SDK — LegacyViGEm Virtual Controller Provider
 * AMD ref: controllers/server/win/GameControllerWinSvr.cpp
 * Namespace: nsdk::ctls::svr
 *
 * Ordered providers:
 *   1. Native DualShock 4 / DualSense HID when the matching UMDF profile exists
 *   2. LegacyViGEm X360 (XInput) and DualShock 4
 *   3. Native Xbox HID (045E:028E) only if ViGEm cannot create an X360 device
 *
 * DualSense has no ViGEm target; labelled DS4 compatibility is the DualSense-only
 * fallback in the lease manager.
 *
 * Input is normalized to semantic button/axis state. No device identity or
 * raw browser/HID report is available to this provider.
 *
 * NSDK_HAS_VIGEM is defined by the build (sdk/CMakeLists.txt) when ViGEmClient
 * is available. When it is unavailable or its driver cannot create a target,
 * attachment fails explicitly while keyboard, mouse, and touch remain usable.
 *
 * ViGEm DS4 API verified against nefarius/ViGEmClient Common.h:
 *   DS4_REPORT { BYTE bThumbLX,bThumbLY,bThumbRX,bThumbRY; USHORT wButtons;
 *                BYTE bSpecial; BYTE bTriggerL,bTriggerR; }   (thumb neutral=0x80)
 *   DS4_BUTTONS: SQUARE=1<<4, CROSS=1<<5, CIRCLE=1<<6, TRIANGLE=1<<7,
 *                SHOULDER_L=1<<8, SHOULDER_R=1<<9, TRIGGER_L=1<<10,
 *                TRIGGER_R=1<<11, SHARE=1<<12, OPTIONS=1<<13,
 *                THUMB_L=1<<14, THUMB_R=1<<15
 *   DS4_SPECIAL_BUTTONS: PS=1<<0, TOUCHPAD=1<<1
 *   DS4_DPAD_DIRECTIONS: N=0,NE=1,E=2,SE=3,S=4,SW=5,W=6,NW=7,NONE=8 (HAT, low nibble of wButtons)
 *   DS4_SET_DPAD / DS4_REPORT_INIT inline helpers.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef _WIN32

#include "WinGamepadInjector.h"

#ifdef NSDK_ENABLE_NIMBUZZ_GENERIC_HID
#include "../NimbuzzGenericHid.h"
#endif
#include "../NimbuzzNativeHid.h"
#include "WinNativeHidSink.h"

#include <chrono>
#include <cmath>
#include <iostream>

namespace nsdk::ctls::svr
{
    // LegacyVigem is an adapter for the retired ViGEm provider only. The
    // attachment coordinator deals in IVirtualControllerTarget and never
    // reaches into ViGEm handles or browser source metadata.
    class LegacyVigemTarget final : public IVirtualControllerTarget
    {
    public:
        LegacyVigemTarget(
            WinGamepadInjector* owner,
            ControllerTargetProfile profile) noexcept
            : m_owner(owner)
            , m_profile(profile)
        {
        }

        ~LegacyVigemTarget() override
        {
            if (m_owner)
                m_owner->DestroyLegacyVigemController();
        }

        ControllerTargetProfile GetProfile() const noexcept override
        {
            return m_profile;
        }

        bool IsReady() const noexcept override
        {
            return m_owner && m_owner->m_pClient && m_owner->m_pTarget &&
                !m_owner->m_vigemFaulted &&
                ((m_profile == ControllerTargetProfile::DUALSHOCK4 &&
                  m_owner->m_isDS4) ||
                 (m_profile == ControllerTargetProfile::XBOX360 &&
                  !m_owner->m_isDS4));
        }

        void ApplyState(const VirtualControllerState& state) noexcept override
        {
            if (m_owner)
                m_owner->ApplyLegacyVigemState(state);
        }

        void Neutralize() noexcept override
        {
            ApplyState(VirtualControllerState{});
        }

    private:
        WinGamepadInjector* m_owner = nullptr;
        ControllerTargetProfile m_profile = ControllerTargetProfile::NONE;
    };

    class LegacyVigemTargetFactory final : public IVirtualControllerTargetFactory
    {
    public:
        explicit LegacyVigemTargetFactory(WinGamepadInjector* owner) noexcept
            : m_owner(owner)
        {
        }

        bool SupportsProfile(ControllerTargetProfile profile) const noexcept override
        {
            return profile == ControllerTargetProfile::XBOX360 ||
                   profile == ControllerTargetProfile::DUALSHOCK4;
        }

        std::unique_ptr<IVirtualControllerTarget> Create(
            ControllerTargetProfile profile,
            int8_t slot) override
        {
            if (!m_owner ||
                slot != static_cast<int8_t>(m_owner->GetGamepadSlot()) ||
                !SupportsProfile(profile))
            {
                return nullptr;
            }

            m_owner->m_targetType =
                profile == ControllerTargetProfile::XBOX360
                    ? GamepadTargetType::XBOX360
                    : GamepadTargetType::DUALSHOCK4;
            m_owner->CreateLegacyVigemController();

            try
            {
                auto target = std::make_unique<LegacyVigemTarget>(m_owner, profile);
                if (target->IsReady())
                    return target;
            }
            catch (...)
            {
                // The cleanup below turns an allocation/provider failure into
                // the same explicit attachment rejection.
            }

            m_owner->DestroyLegacyVigemController();
            m_owner->m_targetType = GamepadTargetType::AUTO;
            return nullptr;
        }

    private:
        WinGamepadInjector* m_owner = nullptr;
    };

    // XInput button flags (mirror of GamepadButton in GameControllerSvr.cpp).
    // Kept local so we can translate the normalized bitmask to DS4 buttons.
    namespace
    {
        enum : uint32_t
        {
            BTN_DPAD_UP        = 0x0001,
            BTN_DPAD_DOWN      = 0x0002,
            BTN_DPAD_LEFT      = 0x0004,
            BTN_DPAD_RIGHT     = 0x0008,
            BTN_START          = 0x0010,   // Options (PS)
            BTN_BACK           = 0x0020,   // Share / Create (PS)
            BTN_LEFT_THUMB     = 0x0040,   // L3
            BTN_RIGHT_THUMB    = 0x0080,   // R3
            BTN_LEFT_SHOULDER  = 0x0100,   // L1
            BTN_RIGHT_SHOULDER = 0x0200,   // R1
            BTN_GUIDE          = 0x0400,   // PS button
            BTN_TOUCHPAD       = 0x0800,   // Touchpad click (PS); reserved in XInput
            BTN_A              = 0x1000,   // Cross
            BTN_B              = 0x2000,   // Circle
            BTN_X              = 0x4000,   // Square
            BTN_Y              = 0x8000,   // Triangle
        };
    }

    WinGamepadInjector::WinGamepadInjector(
        ControllerManagerPtr pControllerManager,
        int8_t index)
        : GameController(pControllerManager, index)
    {
        static WinNativeHidSink nativeHidSink;
        NimbuzzNativeHidTargetFactory::SetReportSink(&nativeHidSink);
        using NativeScope = NimbuzzNativeHidTargetFactory::Scope;
        m_targets.RegisterProvider(
            std::make_unique<NimbuzzNativeHidTargetFactory>(NativeScope::PlayStation));
        m_targets.RegisterProvider(std::make_unique<LegacyVigemTargetFactory>(this));
        m_targets.RegisterProvider(
            std::make_unique<NimbuzzNativeHidTargetFactory>(NativeScope::Xbox));
#ifdef NSDK_ENABLE_NIMBUZZ_GENERIC_HID
        // Opt-in build only. The UMDF game pad driver is not signed or
        // installed, so an unmodified build has no provider for GENERIC_HID and
        // the lease manager can only answer REJECTED_PROVIDER_UNAVAILABLE.
        m_targets.RegisterProvider(std::make_unique<NimbuzzGenericHidTargetFactory>());
#endif
    }

    WinGamepadInjector::~WinGamepadInjector()
    {
        NeutralizeAndDetachVirtualTarget();
    }

    bool WinGamepadInjector::AttachVirtualTarget(
        ControllerTargetProfile profile)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (!m_targets.SupportsProfile(profile))
            return false;
        if (m_target)
        {
            return m_target->IsReady() && m_target->GetProfile() == profile;
        }

        try
        {
            m_target = m_targets.Create(profile, m_iIndex);
        }
        catch (...)
        {
            m_target.reset();
            m_targetType = GamepadTargetType::AUTO;
            return false;
        }
        if (!m_target || !m_target->IsReady() ||
            m_target->GetProfile() != profile)
        {
            m_target.reset();
            m_targetType = GamepadTargetType::AUTO;
            return false;
        }
        m_target->Neutralize();
        return true;
    }

    ControllerTargetProfile WinGamepadInjector::GetAttachedTargetProfile() const noexcept
    {
        return m_target && m_target->IsReady()
            ? m_target->GetProfile()
            : ControllerTargetProfile::NONE;
    }

#ifdef NSDK_HAS_VIGEM

    void WinGamepadInjector::CreateLegacyVigemController()
    {
        // The lease manager has already selected and authorized a concrete
        // target. AUTO must never result in a default X360 allocation.
        if (m_targetType == nsdk::ctls::GamepadTargetType::AUTO) return;
        if (m_pClient && m_pTarget) return;  // already created (reconnect path)

        if (!m_pClient)
        {
            m_pClient = vigem_alloc();
            if (!m_pClient) return;

            VIGEM_ERROR err = vigem_connect(m_pClient);
            if (!VIGEM_SUCCESS(err))
            {
                std::cerr << "[WinGamepadInjector] vigem_connect failed (is the ViGEmBus "
                             "driver installed?) — gamepad " << static_cast<int>(m_iIndex)
                          << " disabled\n";
                vigem_free(m_pClient);
                m_pClient = nullptr;
                return;
            }
        }

        // Factory input has already limited m_targetType to the target profile
        // selected by the session lease manager.
        m_isDS4 = (m_targetType == nsdk::ctls::GamepadTargetType::DUALSHOCK4);

        m_pTarget = m_isDS4 ? vigem_target_ds4_alloc()
                            : vigem_target_x360_alloc();
        if (!m_pTarget) return;

        m_vigemFaulted = false;
        m_rumbleFailed = false;
        m_startNudges = 40;
        VIGEM_ERROR err = vigem_target_add(m_pClient, m_pTarget);
        if (!VIGEM_SUCCESS(err))
        {
            std::cerr << "[WinGamepadInjector] vigem_target_add failed for gamepad "
                      << static_cast<int>(m_iIndex) << "\n";
            vigem_target_free(m_pTarget);
            m_pTarget = nullptr;
            return;
        }

        std::cerr << "[WinGamepadInjector] gamepad " << static_cast<int>(m_iIndex)
                  << " ready as " << (m_isDS4 ? "ViGEm DualShock 4 (PlayStation)"
                                              : "Xbox 360 (XInput)") << "\n";
    }

    void WinGamepadInjector::DestroyLegacyVigemController()
    {
        // vigem_disconnect joins the DS4 output thread, which may still hold a
        // pointer to the target. Free the target only after that join.
        PVIGEM_TARGET target = m_pTarget;
        m_pTarget = nullptr;
        m_rumble.store({});
        if (target && m_pClient)
            vigem_target_remove(m_pClient, target);
        if (m_pClient)
        {
            vigem_disconnect(m_pClient);
            vigem_free(m_pClient);
            m_pClient = nullptr;
        }
        if (target)
            vigem_target_free(target);
    }

    // ── Xbox 360 (XInput) report ─────────────────────────────────────────────
    void WinGamepadInjector::UpdateX360()
    {
        XUSB_REPORT report = {};
        report.sThumbLX = static_cast<SHORT>(std::lround(m_LX * 32767.0f));
        report.sThumbLY = static_cast<SHORT>(std::lround(m_LY * 32767.0f));
        report.sThumbRX = static_cast<SHORT>(std::lround(m_RX * 32767.0f));
        report.sThumbRY = static_cast<SHORT>(std::lround(m_RY * 32767.0f));
        report.bLeftTrigger  = static_cast<BYTE>(std::lround(m_LT * 255.0f));
        report.bRightTrigger = static_cast<BYTE>(std::lround(m_RT * 255.0f));
        // m_Buttons already uses the XUSB_BUTTON bit layout (DPAD/START/BACK/
        // thumbs/shoulders/A/B/X/Y + GUIDE), 1:1 with XUSB_REPORT.wButtons.
        report.wButtons = static_cast<USHORT>(m_Buttons & 0xFFFF & ~BTN_TOUCHPAD);
        // A new device starts with a recorded report whose sticks are up to 10 % off
        // (blob 4 in ViGEmBus XusbPdo.cpp). The driver skips a report that equals its
        // last one, and that starts as all zero, so our neutral state would not
        // replace it. For the first two seconds move a stick by 1/32767 and back.
        if (m_startNudges > 0)
            report.sThumbLX = static_cast<SHORT>(report.sThumbLX ^ (--m_startNudges & 1));
        if (!VIGEM_SUCCESS(vigem_target_x360_update(m_pClient, m_pTarget, report)))
            m_vigemFaulted = true;
    }

    // ── Virtual DualShock 4 report (DualSense source maps here) ──────────────
    void WinGamepadInjector::UpdateDS4()
    {
        DS4_REPORT report;
        DS4_REPORT_INIT(&report);  // thumbs neutral 0x80, D-PAD = NONE

        // Sticks: normalized [-1,1] -> DS4 unsigned byte [0,255], 0x80 center.
        // DS4 Y axes are NOT inverted relative to our convention (up = +1),
        // so DS4 down = larger value -> map y to (1 - (y*0.5+0.5)) like X360 sign.
        auto toByte = [](float v) -> BYTE {
            float s = (v * 0.5f) + 0.5f;             // [-1,1] -> [0,1]
            if (s < 0.0f) s = 0.0f; if (s > 1.0f) s = 1.0f;
            int b = static_cast<int>(std::lround(s * 255.0f));
            return static_cast<BYTE>(b < 0 ? 0 : (b > 255 ? 255 : b));
        };
        report.bThumbLX = toByte(m_LX);
        report.bThumbLY = toByte(-m_LY);   // our +Y = up; DS4 byte 0 = up
        report.bThumbRX = toByte(m_RX);
        report.bThumbRY = toByte(-m_RY);

        report.bTriggerL = static_cast<BYTE>(std::lround(m_LT * 255.0f));
        report.bTriggerR = static_cast<BYTE>(std::lround(m_RT * 255.0f));

        // Face / shoulder / thumb / system buttons -> DS4_BUTTONS bitmask.
        USHORT b = 0;
        if (m_Buttons & BTN_X)              b |= DS4_BUTTON_SQUARE;
        if (m_Buttons & BTN_A)              b |= DS4_BUTTON_CROSS;
        if (m_Buttons & BTN_B)              b |= DS4_BUTTON_CIRCLE;
        if (m_Buttons & BTN_Y)              b |= DS4_BUTTON_TRIANGLE;
        if (m_Buttons & BTN_LEFT_SHOULDER)  b |= DS4_BUTTON_SHOULDER_LEFT;
        if (m_Buttons & BTN_RIGHT_SHOULDER) b |= DS4_BUTTON_SHOULDER_RIGHT;
        // A real DS4 sets these at the start of the pull, not at half travel.
        if (m_LT > 0.03f)                   b |= DS4_BUTTON_TRIGGER_LEFT;   // L2 digital
        if (m_RT > 0.03f)                   b |= DS4_BUTTON_TRIGGER_RIGHT;  // R2 digital
        if (m_Buttons & BTN_BACK)           b |= DS4_BUTTON_SHARE;          // Share/Create
        if (m_Buttons & BTN_START)          b |= DS4_BUTTON_OPTIONS;        // Options
        if (m_Buttons & BTN_LEFT_THUMB)     b |= DS4_BUTTON_THUMB_LEFT;     // L3
        if (m_Buttons & BTN_RIGHT_THUMB)    b |= DS4_BUTTON_THUMB_RIGHT;    // R3
        report.wButtons = b;

        // D-PAD -> HAT (low nibble of wButtons) via DS4_SET_DPAD.
        const bool up    = (m_Buttons & BTN_DPAD_UP)    != 0;
        const bool down  = (m_Buttons & BTN_DPAD_DOWN)  != 0;
        const bool left  = (m_Buttons & BTN_DPAD_LEFT)  != 0;
        const bool right = (m_Buttons & BTN_DPAD_RIGHT) != 0;
        DS4_DPAD_DIRECTIONS dpad = DS4_BUTTON_DPAD_NONE;
        if (up && right)        dpad = DS4_BUTTON_DPAD_NORTHEAST;
        else if (up && left)    dpad = DS4_BUTTON_DPAD_NORTHWEST;
        else if (down && right) dpad = DS4_BUTTON_DPAD_SOUTHEAST;
        else if (down && left)  dpad = DS4_BUTTON_DPAD_SOUTHWEST;
        else if (up)            dpad = DS4_BUTTON_DPAD_NORTH;
        else if (down)          dpad = DS4_BUTTON_DPAD_SOUTH;
        else if (left)          dpad = DS4_BUTTON_DPAD_WEST;
        else if (right)         dpad = DS4_BUTTON_DPAD_EAST;
        DS4_SET_DPAD(&report, dpad);

        // PS button -> bSpecial DS4_SPECIAL_BUTTON_PS (GUIDE in our bitmask).
        BYTE special = 0;
        if (m_Buttons & BTN_GUIDE) special |= DS4_SPECIAL_BUTTON_PS;
        if (m_Buttons & BTN_TOUCHPAD) special |= DS4_SPECIAL_BUTTON_TOUCHPAD;
        report.bSpecial = special;

        VIGEM_ERROR err = m_ds4ShortReport ? VIGEM_ERROR_NOT_SUPPORTED
                                           : SubmitFullDS4Report(report);
        if (err == VIGEM_ERROR_NOT_SUPPORTED) // ViGEmBus before 1.17
        {
            m_ds4ShortReport = true;
            err = vigem_target_ds4_update(m_pClient, m_pTarget, report);
        }
        if (!VIGEM_SUCCESS(err))
            m_vigemFaulted = true;
    }

    // The short DS4_REPORT leaves everything else at the driver's constants. Some
    // games ignore a DualShock 4 whose clock stands still, so fill in what a real
    // one sends. Layout: DS4_REPORT_EX and drivers/hid/hid-playstation.c (Linux).
    VIGEM_ERROR WinGamepadInjector::SubmitFullDS4Report(const DS4_REPORT& basic)
    {
        DS4_REPORT_EX full = {};
        auto& report = full.Report;
        report.bThumbLX = basic.bThumbLX;
        report.bThumbLY = basic.bThumbLY;
        report.bThumbRX = basic.bThumbRX;
        report.bThumbRY = basic.bThumbRY;
        report.wButtons = basic.wButtons;
        report.bTriggerL = basic.bTriggerL;
        report.bTriggerR = basic.bTriggerR;
        // Bits 2-7 count the reports.
        report.bSpecial = static_cast<BYTE>(basic.bSpecial | (m_ds4ReportCounter++ << 2));

        // The clock runs in units of 16/3 microseconds.
        const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        report.wTimestamp = static_cast<USHORT>(now * 3 / 16000);

        // Lying still on a table, in the scale of the calibration report that
        // ViGEmBus gives to games (Ds4Pdo.cpp, HID_REPORT_ID_1).
        report.wGyroX = 1;
        report.wAccelX = -297;
        report.wAccelY = 8032;
        report.wAccelZ = -512;
        report.bBatteryLvl = 0x06;        // as in the driver's own default report
        report.bBatteryLvlSpecial = 0x1B; // on the cable, fully charged

        // The touchpad only clicks with a finger on it, so report one in the
        // middle. Bit 7 set means the finger is up.
        const bool touching = (m_Buttons & BTN_TOUCHPAD) != 0;
        if (touching && !m_ds4Touching)
            ++m_ds4TouchId;
        if (touching || m_ds4Touching)
            ++m_ds4TouchPacket;
        m_ds4Touching = touching;
        report.bTouchPacketsN = 1;
        for (DS4_TOUCH& previous : report.sPreviousTouch)
            previous.bIsUpTrackingNum1 = previous.bIsUpTrackingNum2 = 0x80;
        DS4_TOUCH& touch = report.sCurrentTouch;
        touch.bPacketCounter = m_ds4TouchPacket;
        touch.bIsUpTrackingNum1 = static_cast<BYTE>((touching ? 0 : 0x80) | (m_ds4TouchId & 0x7F));
        touch.bIsUpTrackingNum2 = 0x80;
        constexpr unsigned x = 1920 / 2, y = 943 / 2; // 12 bits each
        touch.bTouchData1[0] = static_cast<BYTE>(x & 0xFF);
        touch.bTouchData1[1] = static_cast<BYTE>((x >> 8) | ((y & 0x0F) << 4));
        touch.bTouchData1[2] = static_cast<BYTE>(y >> 4);

        return vigem_target_ds4_update_ex(m_pClient, m_pTarget, full);
    }

    void WinGamepadInjector::ApplyLegacyVigemState(
        const VirtualControllerState& state) noexcept
    {
        if (!m_pTarget || !m_pClient) return;
        m_LX = state.leftX;
        m_LY = state.leftY;
        m_RX = state.rightX;
        m_RY = state.rightY;
        m_LT = state.leftTrigger;
        m_RT = state.rightTrigger;
        m_Buttons = state.buttons;
        if (m_isDS4) UpdateDS4(); else UpdateX360();
        m_resendTicks = 20;
        m_lastReportMs = ::GetTickCount64();
    }

    // ViGEmBus 1.22 drops a report when the guest has no USB read pending
    // (SubmitReportImpl in XusbPdo.cpp / Ds4Pdo.cpp), and the client library
    // still returns success. A dropped release would leave a stick or button
    // held until the next change, so repeat the current state for a few ticks
    // after each change and occasionally afterwards. The X360 device ignores a
    // report it has already delivered.
    void WinGamepadInjector::Update()
    {
        // Never wait here: this thread holds the controller manager's lock, and
        // an attach keeps m_Guard while the guest starts the device.
        std::unique_lock<std::recursive_mutex> lock(m_Guard, std::try_to_lock);
        if (!lock.owns_lock() || !m_pTarget || !m_pClient || m_vigemFaulted)
            return;
        const ULONGLONG now = ::GetTickCount64();
        PollRumble(now);
        if (m_resendTicks > 0)
            --m_resendTicks;
        else if (now - m_lastReportMs < 100)
            return;
        m_lastReportMs = now;
        if (m_isDS4) UpdateDS4(); else UpdateX360();
    }

    // Reads the motor speeds that the game set, if it set any since the last tick.
    void WinGamepadInjector::PollRumble(ULONGLONG now)
    {
        if (m_rumbleFailed)
            return;

        GamepadRumble rumble;
        VIGEM_ERROR err;
        if (m_isDS4)
        {
            // Report 5 of a DualShock 4 on USB: bit 0 of byte 1 says that the
            // motors in bytes 4 (small) and 5 (large) are meant. Layout:
            // drivers/hid/hid-playstation.c (Linux).
            DS4_OUTPUT_BUFFER report{};
            err = vigem_target_ds4_await_output_report_timeout(
                m_pClient, m_pTarget, 0, &report);
            if (VIGEM_SUCCESS(err) &&
                (report.Buffer[0] != 0x05 || !(report.Buffer[1] & 0x01)))
                return;
            rumble = {report.Buffer[5], report.Buffer[4]};
        }
        else
        {
            err = vigem_target_x360_poll_rumble(
                m_pClient, m_pTarget, &rumble.strong, &rumble.weak);
        }

        if (VIGEM_SUCCESS(err))
        {
            m_rumble.store(rumble);
            m_rumbleMs = now;
            return;
        }
        if (err != VIGEM_ERROR_TIMED_OUT)
        {
            m_rumbleFailed = true;
            std::cerr << "[WinGamepadInjector] no vibration for gamepad "
                      << static_cast<int>(m_iIndex) << ": error 0x"
                      << std::hex << err << std::dec << "\n";
        }
        // A game that crashed never sends the stop. Moonlight uses the same limit.
        if (m_rumbleFailed || now - m_rumbleMs >= 30'000)
            m_rumble.store({});
    }

#else // !NSDK_HAS_VIGEM — graceful no-op (ViGEmClient not available at build time)

    void WinGamepadInjector::CreateLegacyVigemController()
    {
        static bool warned = false;
        if (!warned)
        {
            std::cerr << "[WinGamepadInjector] Built without ViGEmClient (NSDK_HAS_VIGEM "
                         "not defined) — virtual gamepad injection disabled. "
                         "Mouse/keyboard/touch are unaffected.\n";
            warned = true;
        }
        m_pClient = nullptr;
        m_pTarget = nullptr;
    }

    void WinGamepadInjector::DestroyLegacyVigemController() {}

    void WinGamepadInjector::ApplyLegacyVigemState(
        const VirtualControllerState&) noexcept {}

#endif // NSDK_HAS_VIGEM

    void WinGamepadInjector::CreateVirtualController()
    {
        // Targets are created by AttachVirtualTarget only after the server
        // accepts a session-scoped lease. There is no default X360 allocation.
    }

    void WinGamepadInjector::DestroyVirtualController()
    {
        if (m_target)
        {
            m_target->Neutralize();
            m_target.reset(); // LegacyVigemTarget destructor removes the target.
        }
        else
        {
            DestroyLegacyVigemController();
        }
        m_targetType = GamepadTargetType::AUTO;
        m_isDS4 = false;
    }

    void WinGamepadInjector::SetAxisState(
        float lx, float ly, float rx, float ry, float lt, float rt)
    {
        m_LX = lx;
        m_LY = ly;
        m_RX = rx;
        m_RY = ry;
        m_LT = lt;
        m_RT = rt;
        // Every caller follows with SetButtonState, which submits the combined
        // state. Submitting here too would use two guest reads per event.
    }

    void WinGamepadInjector::SetButtonState(uint32_t buttons)
    {
        m_Buttons = buttons;
        if (m_target)
        {
            m_target->ApplyState(VirtualControllerState{
                m_LX, m_LY, m_RX, m_RY, m_LT, m_RT, m_Buttons});
        }
    }

} // namespace nsdk::ctls::svr

#endif // _WIN32

/*
 * NimbusStream SDK — Windows virtual gamepad slot (Server)
 * AMD ref: controllers/server/win/GameControllerWinSvr.h
 * Namespace: nsdk::ctls::svr
 *
 * Native HID creates DualShock 4 and DualSense guest identity when the matching
 * UMDF profile is installed. LegacyVigem is the Xbox XInput target and the
 * DualShock 4 fallback. Native Xbox HID is used only if ViGEm cannot create an
 * X360 device. DualSense HID is first-class (054C:0CE6) with labelled DS4
 * compatibility if that provider is missing.
 * A provider failure is reported to the browser before input is accepted.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32

#include "../GameControllerSvr.h"
#include "../VirtualControllerTarget.h"

#include <atomic>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#ifdef NSDK_HAS_VIGEM
#include <ViGEm/Client.h>
#else
typedef struct _VIGEM_CLIENT* PVIGEM_CLIENT;
typedef struct _VIGEM_TARGET* PVIGEM_TARGET;
#endif

namespace nsdk::ctls::svr
{
    class LegacyVigemTarget;
    class LegacyVigemTargetFactory;

    class WinGamepadInjector : public GameController
    {
    public:
        WinGamepadInjector(ControllerManagerPtr pControllerManager, int8_t index);
        virtual ~WinGamepadInjector();

        bool AttachVirtualTarget(ControllerTargetProfile profile) override;
        ControllerTargetProfile GetAttachedTargetProfile() const noexcept override;
        GamepadRumble GetRumble() const noexcept override { return m_rumble.load(); }
#ifdef NSDK_HAS_VIGEM
        void Update() override;
#endif

    protected:
        void CreateVirtualController() override;
        void DestroyVirtualController() override;
        void SetAxisState(float lx, float ly, float rx, float ry, float lt, float rt) override;
        void SetButtonState(uint32_t buttons) override;

    private:
        friend class LegacyVigemTarget;
        friend class LegacyVigemTargetFactory;

        void CreateLegacyVigemController();
        void DestroyLegacyVigemController();
        void ApplyLegacyVigemState(const VirtualControllerState& state) noexcept;
#ifdef NSDK_HAS_VIGEM
        void UpdateX360();
        void UpdateDS4();
        VIGEM_ERROR SubmitFullDS4Report(const DS4_REPORT& basic);
        void PollRumble(ULONGLONG now);
#endif

        // The concrete provider implementation is deliberately owned through
        // the neutral target interface. It is created only after the lease
        // manager has accepted an attachment.
        VirtualControllerTargetRegistry m_targets;
        std::unique_ptr<IVirtualControllerTarget> m_target;
        PVIGEM_CLIENT m_pClient = nullptr;
        PVIGEM_TARGET m_pTarget = nullptr;
        GamepadTargetType m_targetType = GamepadTargetType::AUTO;
        bool m_isDS4 = false;
        // Set when the bus says the device belongs to another process. That is
        // the only submit failure the ViGEm client library reports.
        bool m_vigemFaulted = false;
        // See SubmitFullDS4Report().
        bool m_ds4ShortReport = false;
        bool m_ds4Touching = false;
        uint8_t m_ds4ReportCounter = 0;
        uint8_t m_ds4TouchId = 0;
        uint8_t m_ds4TouchPacket = 0;
        // See UpdateX360().
        int m_startNudges = 0;
        // See Update().
        int m_resendTicks = 0;
        ULONGLONG m_lastReportMs = 0;
        // See PollRumble().
        std::atomic<GamepadRumble> m_rumble{GamepadRumble{}};
        ULONGLONG m_rumbleMs = 0;
        bool m_rumbleFailed = false;
    };

} // namespace nsdk::ctls::svr

#endif

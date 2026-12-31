/*
 * NimbusStream SDK — Linux uinput Gamepad Injector (Server)
 * AMD ref: controllers/server/lnx/GameControllerLnxSvr.h
 * Namespace: nsdk::ctls::svr
 *
 * Creates virtual gamepad via libevdev-uinput with proper input_absinfo ranges.
 * Uses libevdev_uinput_write_event for event injection with error logging.
 * Supports BTN_DPAD_*, BTN_TL2/TR2, and full ProcessInputEvent dispatch.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#if defined(__linux__) && !defined(__ANDROID__)

#include "../GameControllerSvr.h"

#ifdef NSDK_USE_INPUTTINO
#include "InputtinoGamepadInjector.h"
#include <memory>
#endif

namespace nsdk::ctls::svr
{
    class UinputGamepadInjector : public GameController
    {
    public:
        UinputGamepadInjector(ControllerManagerPtr pControllerManager, int8_t index);
        virtual ~UinputGamepadInjector();

        bool AttachVirtualTarget(ControllerTargetProfile profile) override;
        ControllerTargetProfile GetAttachedTargetProfile() const noexcept override;

        void ProcessInputEvent(const char* eventID, const nsdk::ctls::CtlEvent& event) override;

    protected:
        void CreateVirtualController() override;
        void DestroyVirtualController() override;
        void SetAxisState(float lx, float ly, float rx, float ry, float lt, float rt) override;
        void SetButtonState(uint32_t buttons) override;

    private:
        void SendEventCode(unsigned int type, unsigned int keyCode, int value);
        static std::wstring WideStrError(int errnum);

        struct libevdev*        m_pDev = nullptr;
        struct libevdev_uinput* m_pUiDev = nullptr;
        ControllerTargetProfile m_attachedProfile = ControllerTargetProfile::NONE;
#ifdef NSDK_USE_INPUTTINO
        std::unique_ptr<InputtinoGamepadInjector> m_inputtino;
#endif
    };

} // namespace nsdk::ctls::svr

#endif

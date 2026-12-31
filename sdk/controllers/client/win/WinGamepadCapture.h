/*
 * NimbusStream SDK — Windows XInput Gamepad Capture (Client)
 * AMD ref: controllers/client/win/GameControllerWin.h
 * Namespace: nsdk::ctls
 *
 * Polls XInput for gamepad state: joystick axes, triggers, buttons, D-pad.
 * Sends events through transport. Supports vibration feedback via XInputSetState.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32

#include "../GameController.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <xinput.h>

namespace nsdk::ctls
{
    class WinGamepadCapture : public GameControllerBase
    {
    public:
        WinGamepadCapture(ControllerManagerPtr pControllerManager, DWORD index);
        virtual ~WinGamepadCapture();

        void Update() override;
        void UpdateSensors() override;
        bool ProcessInputEvent(const char* eventID, const CtlEvent& event) override;
        void OnConnectionEstablished() override;
        void OnConnectionTerminated() override;

        Float2D GetLeftStick() const override;
        Float2D GetRightStick() const override;
        float   GetLeftTrigger() const override;
        float   GetRightTrigger() const override;
        bool    IsButtonDown(int button) const override;
        CTRL_DEVICE_STATE GetState() const override;

    private:
        static float NormalizeAxis(SHORT value);
        static float NormalizeTrigger(BYTE value);

        DWORD           m_dwIndex;
        XINPUT_STATE    m_State = {};
        XINPUT_STATE    m_PrevState = {};
        bool            m_bConnected = false;
    };

} // namespace nsdk::ctls

#endif // _WIN32

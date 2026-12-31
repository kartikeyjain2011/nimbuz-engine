/*
 * NimbusStream SDK — Android Gamepad Capture (Client)
 * AMD ref: controllers/client/android/GameControllerAndroid.h
 * Namespace: nsdk::ctls
 *
 * Processes Android InputDevice gamepad events (AKEY_EVENT_*, AMOTION_EVENT_*).
 * Sends gamepad axis and button events through transport.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef __ANDROID__

#include "../GameController.h"
#include <android/input.h>

namespace nsdk::ctls
{
    class AndroidGamepadCapture : public GameControllerBase
    {
    public:
        AndroidGamepadCapture(ControllerManagerPtr pControllerManager, int32_t index);
        virtual ~AndroidGamepadCapture() = default;

        void Update() override {}
        void ProcessKeyEvent(int keyCode, int action);
        void ProcessGenericMotionEvent(int axis, float value);

        Float2D GetLeftStick() const override;
        Float2D GetRightStick() const override;
        float   GetLeftTrigger() const override;
        float   GetRightTrigger() const override;
        bool    IsButtonDown(int button) const override;

    private:
        float m_LeftStickX = 0, m_LeftStickY = 0;
        float m_RightStickX = 0, m_RightStickY = 0;
        float m_LeftTrigger = 0, m_RightTrigger = 0;
        uint32_t m_ButtonMask = 0;
    };

} // namespace nsdk::ctls

#endif

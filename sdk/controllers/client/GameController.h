/*
 * NimbusStream SDK — Abstract Game Controller (Client)
 * AMD ref: controllers/client/GameController.h (ssdk::ctls::GameController)
 * Namespace: nsdk::ctls
 *
 * Base class for platform-specific gamepad capture controllers.
 * Captures joystick axes, triggers, buttons, and D-pad state.
 * Supports vibration/haptic feedback from the server.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "ControllerBase.h"

namespace nsdk::ctls
{
    class GameControllerBase : public ControllerBase
    {
    protected:
        explicit GameControllerBase(ControllerManagerPtr pControllerManager, int32_t index);

    public:
        virtual ~GameControllerBase();

        CTRL_DEVICE_TYPE GetType() const override { return CTRL_DEVICE_TYPE::GAME_CONTROLLER; }

        virtual Float2D GetLeftStick() const = 0;
        virtual Float2D GetRightStick() const = 0;
        virtual float   GetLeftTrigger() const = 0;
        virtual float   GetRightTrigger() const = 0;
        virtual bool    IsButtonDown(int button) const = 0;

    protected:
        void FireEvent(const char* subID, CtlEvent& ev);

        int32_t     m_Index;
        std::recursive_mutex  m_Guard;
    };

} // namespace nsdk::ctls

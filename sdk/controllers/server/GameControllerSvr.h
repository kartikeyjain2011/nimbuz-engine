/*
 * NimbusStream SDK — Abstract Server Game Controller
 * AMD ref: controllers/server/GameControllerSvr.h (ssdk::ctls::svr::GameController)
 * Namespace: nsdk::ctls::svr
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "ControllerBaseSvr.h"
#include "ControllerAttachment.h"
#include <mutex>

namespace nsdk::ctls::svr
{
    class GameController : public ControllerBase, public IGamepadSlotTarget
    {
    public:
        GameController(ControllerManagerPtr pControllerManager, int8_t index);
        virtual ~GameController();

        CTRL_DEVICE_TYPE GetType() const override { return CTRL_DEVICE_TYPE::GAME_CONTROLLER; }
        void ProcessInputEvent(const char* eventID, const nsdk::ctls::CtlEvent& event) override;
        void OnConnectionEstablished() override;
        void OnConnectionTerminated() override;
        uint8_t GetGamepadSlot() const noexcept override
        {
            return static_cast<uint8_t>(m_iIndex);
        }
        ControllerTargetProfile GetAttachedTargetProfile() const noexcept override
        {
            return ControllerTargetProfile::NONE;
        }
        bool AttachVirtualTarget(ControllerTargetProfile) override { return false; }
        void NeutralizeAndDetachVirtualTarget() noexcept override;
        void DispatchGamepadInput(
            const char* eventID,
            const nsdk::ctls::CtlEvent& event) override;
        void DispatchGamepadAnalog(const GamepadAnalogState& state) override;

    protected:
        virtual void CreateVirtualController() = 0;
        virtual void DestroyVirtualController() = 0;
        virtual void SetAxisState(float lx, float ly, float rx, float ry, float lt, float rt) = 0;
        virtual void SetButtonState(uint32_t buttons) = 0;

        void SetButton(uint32_t& state, bool value, uint32_t flag) const;
        void SendHapticFeedback(float leftMotor, float rightMotor);

        int8_t          m_iIndex;
        std::recursive_mutex      m_Guard;
        float           m_LX = 0, m_LY = 0, m_RX = 0, m_RY = 0;
        float           m_LT = 0, m_RT = 0;
        uint32_t        m_Buttons = 0;
    };

} // namespace nsdk::ctls::svr

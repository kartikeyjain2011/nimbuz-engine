/*
 * NimbusStream SDK — Abstract Server Game Controller Implementation
 * AMD ref: controllers/server/GameControllerSvr.cpp
 * Namespace: nsdk::ctls::svr
 *
 * Server-side game controller: receives gamepad events from client
 * transport and injects them into the host OS via virtual controller.
 *
 * AMD's GameControllerSvr has:
 *   - Constructor: build device ID from index, call CreateXInputController
 *   - CreateXInputController: load AMFXInputCreateController from DLL,
 *     create Xbox360 virtual controller, set haptic callback
 *   - ProcessInputEvent: comprehensive event dispatch for all gamepad inputs:
 *     - Triggers: TRIGGER_LEFT_VALUE, TRIGGER_RIGHT_VALUE (float)
 *     - Joysticks: JOYSTICK_LEFT_VALUE, JOYSTICK_RIGHT_VALUE (Float2D)
 *     - D-pad: DPAD_UP/DOWN/LEFT/RIGHT_CLICK (bool → button flags)
 *     - Thumbsticks: JOYSTICK_LEFT/RIGHT_CLICK (bool → button flags)
 *     - System: SYSTEM_CLICK (Start), APPMENU_CLICK (Back)
 *     - Shoulders: GRIP_LEFT/RIGHT_CLICK (bool → button flags)
 *     - Face buttons: A/B/X/Y_CLICK (bool → button flags)
 *   - SetButtonState: set/clear individual button flag bits
 *   - OnHaptic callback: receive haptic events from virtual controller,
 *     forward as DEVICE_CTRL_HAPTIC_STATE Float2D(left, right) to client
 *   - XInput button flag constants matching XINPUT_GAMEPAD_*
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "GameControllerSvr.h"
#include "ControllerManagerSvr.h"
#include <algorithm>
#include <cstring>

namespace nsdk::ctls::svr
{
    // -------------------------------------------------------------------------
    // XInput-compatible button flags
    // Match XINPUT_GAMEPAD_* / AMF_XINPUT_GAMEPAD_* constants
    // -------------------------------------------------------------------------
    enum GamepadButton : uint32_t
    {
        GP_DPAD_UP          = 0x0001,
        GP_DPAD_DOWN        = 0x0002,
        GP_DPAD_LEFT        = 0x0004,
        GP_DPAD_RIGHT       = 0x0008,
        GP_START            = 0x0010,
        GP_BACK             = 0x0020,
        GP_LEFT_THUMB       = 0x0040,
        GP_RIGHT_THUMB      = 0x0080,
        GP_LEFT_SHOULDER    = 0x0100,
        GP_RIGHT_SHOULDER   = 0x0200,
        GP_GUIDE            = 0x0400,
        GP_TOUCHPAD         = 0x0800,   // PlayStation touchpad click, not XInput
        GP_A                = 0x1000,
        GP_B                = 0x2000,
        GP_X                = 0x4000,
        GP_Y                = 0x8000,
    };

    // -------------------------------------------------------------------------
    // Constructor — build device ID from index
    // AMD: m_ID = DEVICE_GAME_CONTROLLER + char('0' + index)
    // -------------------------------------------------------------------------
    GameController::GameController(ControllerManagerPtr pControllerManager, int8_t index)
        : ControllerBase(pControllerManager)
        , m_iIndex(index)
    {
        m_ID = std::string(DEVICE_GAME_CONTROLLER) + std::string(1, static_cast<char>('0' + m_iIndex));

        // Subclass will call CreateVirtualController() after construction
    }

    GameController::~GameController()
    {
        // Note: Do NOT call DestroyVirtualController() here — it's pure virtual.
        // Subclass destructors must call DestroyVirtualController() themselves.
    }

    // -------------------------------------------------------------------------
    // SetButton — set or clear a button flag bit
    // AMD: if (bValue) state |= flag; else state &= (~flag);
    // -------------------------------------------------------------------------
    void GameController::SetButton(uint32_t& state, bool value, uint32_t flag) const
    {
        if (value)
            state |= flag;
        else
            state &= ~flag;
    }

    void GameController::NeutralizeAndDetachVirtualTarget() noexcept
    {
        try
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            // Reset every semantic input before destroying the guest target.
            // In particular, trigger values are floats, so clearing only the
            // digital button mask would leave a fractional L2/R2 asserted.
            m_LX = m_LY = m_RX = m_RY = m_LT = m_RT = 0.0f;
            m_Buttons = 0;
            SetAxisState(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
            SetButtonState(0);
            DestroyVirtualController();
        }
        catch (...)
        {
            // Teardown is a safety boundary. A provider exception must not
            // prevent lease revocation or let an old session retain ownership.
        }
    }

    void GameController::DispatchGamepadInput(
        const char* eventID,
        const nsdk::ctls::CtlEvent& event)
    {
        ProcessInputEvent(eventID, event);
    }

    void GameController::DispatchGamepadAnalog(const GamepadAnalogState& state)
    {
        const float lx = std::clamp(state.leftX, -1.0f, 1.0f);
        const float ly = std::clamp(state.leftY, -1.0f, 1.0f);
        const float rx = std::clamp(state.rightX, -1.0f, 1.0f);
        const float ry = std::clamp(state.rightY, -1.0f, 1.0f);
        const float lt = std::clamp(state.leftTrigger, 0.0f, 1.0f);
        const float rt = std::clamp(state.rightTrigger, 0.0f, 1.0f);

        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        // The browser sends the state at a steady rate, mostly unchanged.
        if (lx == m_LX && ly == m_LY && rx == m_RX && ry == m_RY &&
            lt == m_LT && rt == m_RT)
            return;
        m_LX = lx;
        m_LY = ly;
        m_RX = rx;
        m_RY = ry;
        m_LT = lt;
        m_RT = rt;
        SetAxisState(m_LX, m_LY, m_RX, m_RY, m_LT, m_RT);
        SetButtonState(m_Buttons);
    }

    // -------------------------------------------------------------------------
    // ProcessInputEvent — dispatch all gamepad input events
    // AMD reads event type, updates internal state, then calls
    // m_pXInputController->SetState() to push to virtual controller
    // -------------------------------------------------------------------------
    void GameController::ProcessInputEvent(const char* eventID, const nsdk::ctls::CtlEvent& event)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        bool stateChanged = true;

        // Triggers (float 0.0-1.0)
        if (std::strcmp(eventID, DEVICE_CTRL_TRIGGER_LEFT_VALUE) == 0)
        {
            if (auto* v = std::get_if<float>(&event.value))
                m_LT = *v;
        }
        else if (std::strcmp(eventID, DEVICE_CTRL_TRIGGER_RIGHT_VALUE) == 0)
        {
            if (auto* v = std::get_if<float>(&event.value))
                m_RT = *v;
        }
        // Joysticks (Float2D)
        else if (std::strcmp(eventID, DEVICE_CTRL_JOYSTICK_LEFT_VALUE) == 0)
        {
            if (auto* v = std::get_if<Float2D>(&event.value))
            {
                m_LX = std::clamp(v->x, -1.0f, 1.0f);
                m_LY = std::clamp(v->y, -1.0f, 1.0f);
            }
        }
        else if (std::strcmp(eventID, DEVICE_CTRL_JOYSTICK_RIGHT_VALUE) == 0)
        {
            if (auto* v = std::get_if<Float2D>(&event.value))
            {
                m_RX = std::clamp(v->x, -1.0f, 1.0f);
                m_RY = std::clamp(v->y, -1.0f, 1.0f);
            }
        }
        // D-pad buttons
        else if (std::strcmp(eventID, DEVICE_CTRL_DPAD_UP_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SetButton(m_Buttons, *v, GP_DPAD_UP);
        }
        else if (std::strcmp(eventID, DEVICE_CTRL_DPAD_DOWN_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SetButton(m_Buttons, *v, GP_DPAD_DOWN);
        }
        else if (std::strcmp(eventID, DEVICE_CTRL_DPAD_LEFT_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SetButton(m_Buttons, *v, GP_DPAD_LEFT);
        }
        else if (std::strcmp(eventID, DEVICE_CTRL_DPAD_RIGHT_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SetButton(m_Buttons, *v, GP_DPAD_RIGHT);
        }
        // Thumbstick clicks
        else if (std::strcmp(eventID, DEVICE_CTRL_JOYSTICK_LEFT_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SetButton(m_Buttons, *v, GP_LEFT_THUMB);
        }
        else if (std::strcmp(eventID, DEVICE_CTRL_JOYSTICK_RIGHT_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SetButton(m_Buttons, *v, GP_RIGHT_THUMB);
        }
        // System buttons
        else if (std::strcmp(eventID, DEVICE_CTRL_SYSTEM_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SetButton(m_Buttons, *v, GP_START);
        }
        else if (std::strcmp(eventID, DEVICE_CTRL_APPMENU_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SetButton(m_Buttons, *v, GP_BACK);
        }
        else if (std::strcmp(eventID, DEVICE_CTRL_MODE_CLICK) == 0)
        {
            // W3C Standard Gamepad button 16 is the Guide/Home button.
            // WinGamepadInjector maps this bit to XUSB_GAMEPAD_GUIDE for the
            // Xbox virtual target and DS4_SPECIAL_BUTTON_PS for DS4.
            if (auto* v = std::get_if<bool>(&event.value))
                SetButton(m_Buttons, *v, GP_GUIDE);
        }
        else if (std::strcmp(eventID, DEVICE_CTRL_TRACKPAD_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SetButton(m_Buttons, *v, GP_TOUCHPAD);
        }
        // Shoulder buttons
        else if (std::strcmp(eventID, DEVICE_CTRL_GRIP_LEFT_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SetButton(m_Buttons, *v, GP_LEFT_SHOULDER);
        }
        else if (std::strcmp(eventID, DEVICE_CTRL_GRIP_RIGHT_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SetButton(m_Buttons, *v, GP_RIGHT_SHOULDER);
        }
        // Face buttons
        else if (std::strcmp(eventID, DEVICE_CTRL_A_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SetButton(m_Buttons, *v, GP_A);
        }
        else if (std::strcmp(eventID, DEVICE_CTRL_B_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SetButton(m_Buttons, *v, GP_B);
        }
        else if (std::strcmp(eventID, DEVICE_CTRL_X_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SetButton(m_Buttons, *v, GP_X);
        }
        else if (std::strcmp(eventID, DEVICE_CTRL_Y_CLICK) == 0)
        {
            if (auto* v = std::get_if<bool>(&event.value))
                SetButton(m_Buttons, *v, GP_Y);
        }
        else
        {
            stateChanged = false;
        }

        // Push updated state to virtual controller
        if (stateChanged)
        {
            SetAxisState(m_LX, m_LY, m_RX, m_RY, m_LT, m_RT);
            SetButtonState(m_Buttons);
        }
    }

    // -------------------------------------------------------------------------
    // SendHapticFeedback — forward haptic events to client
    // AMD's OnHaptic callback receives haptic from virtual controller
    // and sends DEVICE_CTRL_HAPTIC_STATE Float2D(left, right) to client
    // -------------------------------------------------------------------------
    void GameController::SendHapticFeedback(float leftMotor, float rightMotor)
    {
        if (m_pControllerManager != nullptr)
        {
            nsdk::ctls::CtlEvent ev;
            ev.value = Float2D{leftMotor, rightMotor};
            std::string eventID = std::string(GetID()) + DEVICE_CTRL_HAPTIC_STATE;
            m_pControllerManager->SendControllerEvent(eventID.c_str(), &ev);
        }
    }

    // -------------------------------------------------------------------------
    // OnConnectionEstablished / OnConnectionTerminated
    // -------------------------------------------------------------------------
    void GameController::OnConnectionEstablished()
    {
        ControllerBase::OnConnectionEstablished();
        // Guest targets are created only after a session-scoped attachment is
        // accepted. Startup must not reserve an implicit X360 device.
    }

    void GameController::OnConnectionTerminated()
    {
        ControllerBase::OnConnectionTerminated();
        NeutralizeAndDetachVirtualTarget();
    }

} // namespace nsdk::ctls::svr

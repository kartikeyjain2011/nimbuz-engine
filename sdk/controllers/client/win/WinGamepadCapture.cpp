/*
 * NimbusStream SDK — Windows XInput Gamepad Capture Implementation
 * AMD ref: controllers/client/win/GameControllerWin.cpp
 * Namespace: nsdk::ctls
 *
 * Full implementation with:
 *   - OnConnectionEstablished/Terminated sending device connected/disconnected
 *   - XInputGetCapabilities check in UpdateSensors before polling state
 *   - Explicit per-field state change detection (each trigger, each stick
 *     axis pair, each button individually compared)
 *   - ProcessInputEvent for haptic feedback with XInputSetState vibration
 *   - Proper normalization (triggers /255, sticks /32767)
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef _WIN32

#include "WinGamepadCapture.h"
#include "../ControllerManager.h"
#include <cmath>
#include <cstring>

#pragma comment(lib, "xinput.lib")

namespace nsdk::ctls
{
    // =========================================================================
    // Constructor
    // AMD: GameController(pControllerManager, iIndex) with zeroed state
    // =========================================================================
    WinGamepadCapture::WinGamepadCapture(ControllerManagerPtr pControllerManager, DWORD index)
        : GameControllerBase(pControllerManager, static_cast<int32_t>(index))
        , m_dwIndex(index)
    {
        std::memset(&m_State, 0, sizeof(m_State));
        std::memset(&m_PrevState, 0, sizeof(m_PrevState));

        // Register event IDs for this controller
        // AMD: builds event ID list from device ID + sub-IDs
        m_EventIDs.push_back(std::string(m_ID) + DEVICE_CTRL_JOYSTICK_LEFT_VALUE);
        m_EventIDs.push_back(std::string(m_ID) + DEVICE_CTRL_JOYSTICK_RIGHT_VALUE);
        m_EventIDs.push_back(std::string(m_ID) + DEVICE_CTRL_TRIGGER_LEFT_VALUE);
        m_EventIDs.push_back(std::string(m_ID) + DEVICE_CTRL_TRIGGER_RIGHT_VALUE);
        m_EventIDs.push_back(std::string(m_ID) + DEVICE_CTRL_HAPTIC_STATE);
    }

    WinGamepadCapture::~WinGamepadCapture()
    {
        // Stop any active vibration on destruction
        if (m_bConnected)
        {
            XINPUT_VIBRATION vib = {};
            XInputSetState(m_dwIndex, &vib);
        }
    }

    void WinGamepadCapture::Update()
    {
        // Polling handled in UpdateSensors
    }

    // =========================================================================
    // UpdateSensors — called from sensor polling thread (4ms interval)
    // AMD: checks XInputGetCapabilities before calling Update()
    // This ensures we only poll controllers that are actually connected
    // and have gamepad capabilities
    // =========================================================================
    void WinGamepadCapture::UpdateSensors()
    {
        // AMD: XInputGetCapabilities check before polling
        XINPUT_CAPABILITIES caps = {};
        if (XInputGetCapabilities(m_dwIndex, XINPUT_FLAG_GAMEPAD, &caps) != ERROR_SUCCESS)
        {
            // Controller not connected or doesn't have gamepad capabilities
            if (m_bConnected)
            {
                m_bConnected = false;
                // Could fire a disconnection event here
            }
            return;
        }

        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        // Get current state
        XINPUT_STATE state = {};
        if (XInputGetState(m_dwIndex, &state) != ERROR_SUCCESS)
        {
            m_bConnected = false;
            return;
        }

        bool wasConnected = m_bConnected;
        m_bConnected = true;
        m_PrevState = m_State;

        const XINPUT_GAMEPAD& gp = state.Gamepad;
        const XINPUT_GAMEPAD& prev = m_PrevState.Gamepad;

        // ---- Triggers — explicit per-field comparison ----
        // AMD: if (m_State.Gamepad.bLeftTrigger != state.Gamepad.bLeftTrigger)
        if (prev.bLeftTrigger != gp.bLeftTrigger)
        {
            CtlEvent ev;
            ev.value = static_cast<float>(gp.bLeftTrigger) / 255.0f;
            FireEvent(DEVICE_CTRL_TRIGGER_LEFT_VALUE, ev);
        }

        if (prev.bRightTrigger != gp.bRightTrigger)
        {
            CtlEvent ev;
            ev.value = static_cast<float>(gp.bRightTrigger) / 255.0f;
            FireEvent(DEVICE_CTRL_TRIGGER_RIGHT_VALUE, ev);
        }

        // ---- Left stick — compare both axes together ----
        // AMD: if (m_State.Gamepad.sThumbLX != state.Gamepad.sThumbLX || ...sThumbLY)
        if (prev.sThumbLX != gp.sThumbLX || prev.sThumbLY != gp.sThumbLY)
        {
            CtlEvent ev;
            ev.value = Float2D{
                static_cast<float>(gp.sThumbLX) / 32767.0f,
                static_cast<float>(gp.sThumbLY) / 32767.0f
            };
            FireEvent(DEVICE_CTRL_JOYSTICK_LEFT_VALUE, ev);
        }

        // ---- Right stick — compare both axes together ----
        if (prev.sThumbRX != gp.sThumbRX || prev.sThumbRY != gp.sThumbRY)
        {
            CtlEvent ev;
            ev.value = Float2D{
                static_cast<float>(gp.sThumbRX) / 32767.0f,
                static_cast<float>(gp.sThumbRY) / 32767.0f
            };
            FireEvent(DEVICE_CTRL_JOYSTICK_RIGHT_VALUE, ev);
        }

        // ---- Buttons — explicit per-button comparison ----
        // AMD: each button checked individually with its own if statement
        struct ButtonMap { WORD flag; const char* id; };
        static const ButtonMap buttons[] = {
            {XINPUT_GAMEPAD_DPAD_UP,        DEVICE_CTRL_DPAD_UP_CLICK},
            {XINPUT_GAMEPAD_DPAD_DOWN,      DEVICE_CTRL_DPAD_DOWN_CLICK},
            {XINPUT_GAMEPAD_DPAD_LEFT,      DEVICE_CTRL_DPAD_LEFT_CLICK},
            {XINPUT_GAMEPAD_DPAD_RIGHT,     DEVICE_CTRL_DPAD_RIGHT_CLICK},
            {XINPUT_GAMEPAD_START,          DEVICE_CTRL_SYSTEM_CLICK},
            {XINPUT_GAMEPAD_BACK,           DEVICE_CTRL_APPMENU_CLICK},
            {XINPUT_GAMEPAD_LEFT_THUMB,     DEVICE_CTRL_JOYSTICK_LEFT_CLICK},
            {XINPUT_GAMEPAD_RIGHT_THUMB,    DEVICE_CTRL_JOYSTICK_RIGHT_CLICK},
            {XINPUT_GAMEPAD_LEFT_SHOULDER,  DEVICE_CTRL_GRIP_LEFT_CLICK},
            {XINPUT_GAMEPAD_RIGHT_SHOULDER, DEVICE_CTRL_GRIP_RIGHT_CLICK},
            {XINPUT_GAMEPAD_A,              DEVICE_CTRL_A_CLICK},
            {XINPUT_GAMEPAD_B,              DEVICE_CTRL_B_CLICK},
            {XINPUT_GAMEPAD_X,              DEVICE_CTRL_X_CLICK},
            {XINPUT_GAMEPAD_Y,              DEVICE_CTRL_Y_CLICK},
        };

        for (const auto& btn : buttons)
        {
            bool now = (gp.wButtons & btn.flag) != 0;
            bool was = (prev.wButtons & btn.flag) != 0;
            if (now != was)
            {
                CtlEvent ev;
                ev.value = now;
                FireEvent(btn.id, ev);
            }
        }

        m_State = state;
    }

    // =========================================================================
    // ProcessInputEvent — handle haptic feedback from server
    // AMD: receives DEVICE_CTRL_HAPTIC_STATE Float2D(left, right),
    // calls XInputSetState with wLeftMotorSpeed/wRightMotorSpeed * 65535
    // =========================================================================
    bool WinGamepadCapture::ProcessInputEvent(const char* eventID, const CtlEvent& event)
    {
        if (std::strcmp(eventID, DEVICE_CTRL_HAPTIC_STATE) == 0)
        {
            if (auto* f2d = std::get_if<Float2D>(&event.value))
            {
                XINPUT_VIBRATION vib = {};
                vib.wLeftMotorSpeed = static_cast<WORD>(f2d->x * 65535.0f);
                vib.wRightMotorSpeed = static_cast<WORD>(f2d->y * 65535.0f);
                XInputSetState(m_dwIndex, &vib);
                return true;
            }
        }
        return false;
    }

    // =========================================================================
    // OnConnectionEstablished — notify transport of device connection
    // AMD: sends SendDeviceConnected(GetID(), GetType(), m_Description)
    // =========================================================================
    void WinGamepadCapture::OnConnectionEstablished()
    {
        if (m_pControllerManager != nullptr)
        {
            auto pTransport = m_pControllerManager->GetClientTransport();
            if (pTransport != nullptr)
            {
                pTransport->SendDeviceConnected(GetID(),
                    static_cast<nsdk::NCtlDeviceType>(GetType()), m_Description.c_str());
            }
        }
    }

    // =========================================================================
    // OnConnectionTerminated — stop vibration, notify transport
    // AMD: sends SendDeviceDisconnected(GetID())
    // =========================================================================
    void WinGamepadCapture::OnConnectionTerminated()
    {
        // Stop vibration on disconnect
        XINPUT_VIBRATION vib = {};
        XInputSetState(m_dwIndex, &vib);

        if (m_pControllerManager != nullptr)
        {
            auto pTransport = m_pControllerManager->GetClientTransport();
            if (pTransport != nullptr)
            {
                pTransport->SendDeviceDisconnected(GetID());
            }
        }
    }

    // =========================================================================
    // Accessors — AMD: direct field access with normalization
    // =========================================================================
    Float2D WinGamepadCapture::GetLeftStick() const
    {
        return {NormalizeAxis(m_State.Gamepad.sThumbLX), NormalizeAxis(m_State.Gamepad.sThumbLY)};
    }

    Float2D WinGamepadCapture::GetRightStick() const
    {
        return {NormalizeAxis(m_State.Gamepad.sThumbRX), NormalizeAxis(m_State.Gamepad.sThumbRY)};
    }

    float WinGamepadCapture::GetLeftTrigger() const
    {
        return NormalizeTrigger(m_State.Gamepad.bLeftTrigger);
    }

    float WinGamepadCapture::GetRightTrigger() const
    {
        return NormalizeTrigger(m_State.Gamepad.bRightTrigger);
    }

    bool WinGamepadCapture::IsButtonDown(int button) const
    {
        return (m_State.Gamepad.wButtons & static_cast<WORD>(button)) != 0;
    }

    // =========================================================================
    // GetState — return connection state
    // AMD: tracks connected/disconnected state
    // =========================================================================
    CTRL_DEVICE_STATE WinGamepadCapture::GetState() const
    {
        return m_bConnected ? CTRL_DEVICE_STATE::CONNECTED : CTRL_DEVICE_STATE::DISCONNECTED;
    }

    // =========================================================================
    // NormalizeAxis — normalize SHORT axis value to -1.0..1.0
    // AMD: state.Gamepad.sThumbLX / 32767.f
    // Handles asymmetric range: -32768..32767
    // =========================================================================
    float WinGamepadCapture::NormalizeAxis(SHORT value)
    {
        if (value < 0)
            return static_cast<float>(value) / 32768.0f;
        return static_cast<float>(value) / 32767.0f;
    }

    // =========================================================================
    // NormalizeTrigger — normalize BYTE trigger value to 0.0..1.0
    // AMD: state.Gamepad.bLeftTrigger / 255.f
    // =========================================================================
    float WinGamepadCapture::NormalizeTrigger(BYTE value)
    {
        return static_cast<float>(value) / 255.0f;
    }

} // namespace nsdk::ctls

#endif // _WIN32

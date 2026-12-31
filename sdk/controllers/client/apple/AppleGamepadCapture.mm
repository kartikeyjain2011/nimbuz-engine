/*
 * NimbusStream SDK — Apple GameController Gamepad Capture Implementation
 * Namespace: nsdk::ctls
 *
 * Objective-C++ (.mm): bridges Apple's GameController framework to the SDK's
 * CtlEvent / ControllerManager path. Compiled only on Apple platforms.
 *
 * GCExtendedGamepad element reference (verified, developer.apple.com/
 * documentation/gamecontroller/gcextendedgamepad):
 *   leftShoulder, rightShoulder        GCControllerButtonInput (LB/RB)
 *   leftTrigger,  rightTrigger         GCControllerButtonInput (analog 0..1)
 *   buttonA/B/X/Y                      GCControllerButtonInput (face)
 *   buttonMenu                         GCControllerButtonInput (Start/Menu)
 *   buttonOptions  (optional)          GCControllerButtonInput (Back/View)
 *   buttonHome     (optional)          GCControllerButtonInput (Guide)
 *   dpad                               GCControllerDirectionPad (.up/.down/.left/.right)
 *   leftThumbstick, rightThumbstick    GCControllerDirectionPad (.xAxis/.yAxis -1..1, +Y up)
 *   leftThumbstickButton  (optional)   GCControllerButtonInput (LS click)
 *   rightThumbstickButton (optional)   GCControllerButtonInput (RS click)
 *
 * Apple thumbstick +Y is UP, which matches XInput / the Nimbus stick
 * convention, so (unlike the W3C browser gamepad path) NO Y inversion.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef __APPLE__

#import <GameController/GameController.h>

#include "AppleGamepadCapture.h"
#include "../ControllerManager.h"
#include <cstring>

namespace nsdk::ctls
{
    // XUSB wButtons bit layout — kept identical to the Windows capture so the
    // server-side injector (which already matches XInput) is platform-agnostic.
    namespace
    {
        constexpr uint32_t XB_DPAD_UP    = 0x0001;
        constexpr uint32_t XB_DPAD_DOWN  = 0x0002;
        constexpr uint32_t XB_DPAD_LEFT  = 0x0004;
        constexpr uint32_t XB_DPAD_RIGHT = 0x0008;
        constexpr uint32_t XB_START      = 0x0010; // Menu
        constexpr uint32_t XB_BACK       = 0x0020; // Options/View
        constexpr uint32_t XB_LTHUMB     = 0x0040;
        constexpr uint32_t XB_RTHUMB     = 0x0080;
        constexpr uint32_t XB_LSHOULDER  = 0x0100;
        constexpr uint32_t XB_RSHOULDER  = 0x0200;
        constexpr uint32_t XB_GUIDE      = 0x0400; // Home
        constexpr uint32_t XB_A          = 0x1000;
        constexpr uint32_t XB_B          = 0x2000;
        constexpr uint32_t XB_X          = 0x4000;
        constexpr uint32_t XB_Y          = 0x8000;
    }

    AppleGamepadCapture::AppleGamepadCapture(ControllerManagerPtr pControllerManager, int32_t index)
        : GameControllerBase(pControllerManager, index)
    {
        m_EventIDs.push_back(std::string(m_ID) + DEVICE_CTRL_JOYSTICK_LEFT_VALUE);
        m_EventIDs.push_back(std::string(m_ID) + DEVICE_CTRL_JOYSTICK_RIGHT_VALUE);
        m_EventIDs.push_back(std::string(m_ID) + DEVICE_CTRL_TRIGGER_LEFT_VALUE);
        m_EventIDs.push_back(std::string(m_ID) + DEVICE_CTRL_TRIGGER_RIGHT_VALUE);
        m_EventIDs.push_back(std::string(m_ID) + DEVICE_CTRL_HAPTIC_STATE);
    }

    AppleGamepadCapture::~AppleGamepadCapture()
    {
        DetachController();
    }

    // =========================================================================
    // AttachController — install the GCExtendedGamepad valueChangedHandler.
    // =========================================================================
    void AppleGamepadCapture::AttachController(void* gcController)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_pController = gcController;
        m_bConnected = (gcController != nullptr);

        GCController* controller = (__bridge GCController*)gcController;
        GCExtendedGamepad* pad = controller.extendedGamepad;
        if (pad == nil) return;

        __block AppleGamepadCapture* self = this;
        pad.valueChangedHandler = ^(GCExtendedGamepad* gamepad, GCControllerElement* /*element*/) {
            self->OnGamepadValueChanged((__bridge void*)gamepad);
        };
    }

    void AppleGamepadCapture::DetachController()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (m_pController != nullptr)
        {
            GCController* controller = (__bridge GCController*)m_pController;
            GCExtendedGamepad* pad = controller.extendedGamepad;
            if (pad != nil)
                pad.valueChangedHandler = nil;
            m_pController = nullptr;
        }
        m_bConnected = false;
    }

    // =========================================================================
    // OnGamepadValueChanged — read full state, diff, fire changed elements.
    // Mirrors WinGamepadCapture::UpdateSensors' per-field change detection.
    // =========================================================================
    void AppleGamepadCapture::OnGamepadValueChanged(void* extendedGamepad)
    {
        GCExtendedGamepad* gp = (__bridge GCExtendedGamepad*)extendedGamepad;
        if (gp == nil) return;

        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        // ---- Analog sticks (Apple +Y up == Nimbus/XInput +Y up) ----
        Float2D leftStick{ gp.leftThumbstick.xAxis.value,  gp.leftThumbstick.yAxis.value };
        Float2D rightStick{ gp.rightThumbstick.xAxis.value, gp.rightThumbstick.yAxis.value };

        if (leftStick.x != m_LeftStick.x || leftStick.y != m_LeftStick.y)
        {
            m_LeftStick = leftStick;
            CtlEvent ev; ev.value = leftStick;
            FireEvent(DEVICE_CTRL_JOYSTICK_LEFT_VALUE, ev);
        }
        if (rightStick.x != m_RightStick.x || rightStick.y != m_RightStick.y)
        {
            m_RightStick = rightStick;
            CtlEvent ev; ev.value = rightStick;
            FireEvent(DEVICE_CTRL_JOYSTICK_RIGHT_VALUE, ev);
        }

        // ---- Analog triggers (0..1) ----
        float lt = gp.leftTrigger.value;
        float rt = gp.rightTrigger.value;
        if (lt != m_LeftTrigger)
        {
            m_LeftTrigger = lt;
            CtlEvent ev; ev.value = lt;
            FireEvent(DEVICE_CTRL_TRIGGER_LEFT_VALUE, ev);
        }
        if (rt != m_RightTrigger)
        {
            m_RightTrigger = rt;
            CtlEvent ev; ev.value = rt;
            FireEvent(DEVICE_CTRL_TRIGGER_RIGHT_VALUE, ev);
        }

        // ---- Build the current button mask (XUSB layout) ----
        uint32_t mask = 0;
        if (gp.dpad.up.isPressed)            mask |= XB_DPAD_UP;
        if (gp.dpad.down.isPressed)          mask |= XB_DPAD_DOWN;
        if (gp.dpad.left.isPressed)          mask |= XB_DPAD_LEFT;
        if (gp.dpad.right.isPressed)         mask |= XB_DPAD_RIGHT;
        if (gp.buttonMenu.isPressed)         mask |= XB_START;
        if (gp.buttonOptions != nil && gp.buttonOptions.isPressed) mask |= XB_BACK;
        if (gp.leftThumbstickButton != nil && gp.leftThumbstickButton.isPressed)   mask |= XB_LTHUMB;
        if (gp.rightThumbstickButton != nil && gp.rightThumbstickButton.isPressed) mask |= XB_RTHUMB;
        if (gp.leftShoulder.isPressed)       mask |= XB_LSHOULDER;
        if (gp.rightShoulder.isPressed)      mask |= XB_RSHOULDER;
        if (gp.buttonHome != nil && gp.buttonHome.isPressed) mask |= XB_GUIDE;
        if (gp.buttonA.isPressed)            mask |= XB_A;
        if (gp.buttonB.isPressed)            mask |= XB_B;
        if (gp.buttonX.isPressed)            mask |= XB_X;
        if (gp.buttonY.isPressed)            mask |= XB_Y;

        // ---- Diff per-button and fire click events with canonical IDs ----
        struct ButtonMap { uint32_t flag; const char* id; };
        static const ButtonMap buttons[] = {
            {XB_DPAD_UP,    DEVICE_CTRL_DPAD_UP_CLICK},
            {XB_DPAD_DOWN,  DEVICE_CTRL_DPAD_DOWN_CLICK},
            {XB_DPAD_LEFT,  DEVICE_CTRL_DPAD_LEFT_CLICK},
            {XB_DPAD_RIGHT, DEVICE_CTRL_DPAD_RIGHT_CLICK},
            {XB_START,      DEVICE_CTRL_SYSTEM_CLICK},
            {XB_BACK,       DEVICE_CTRL_APPMENU_CLICK},
            {XB_LTHUMB,     DEVICE_CTRL_JOYSTICK_LEFT_CLICK},
            {XB_RTHUMB,     DEVICE_CTRL_JOYSTICK_RIGHT_CLICK},
            {XB_LSHOULDER,  DEVICE_CTRL_GRIP_LEFT_CLICK},
            {XB_RSHOULDER,  DEVICE_CTRL_GRIP_RIGHT_CLICK},
            {XB_A,          DEVICE_CTRL_A_CLICK},
            {XB_B,          DEVICE_CTRL_B_CLICK},
            {XB_X,          DEVICE_CTRL_X_CLICK},
            {XB_Y,          DEVICE_CTRL_Y_CLICK},
        };

        for (const auto& btn : buttons)
        {
            bool now = (mask & btn.flag) != 0;
            bool was = (m_ButtonMask & btn.flag) != 0;
            if (now != was)
            {
                CtlEvent ev; ev.value = now;
                FireEvent(btn.id, ev);
            }
        }
        m_ButtonMask = mask;
    }

    // =========================================================================
    // ProcessInputEvent — haptic feedback from server (DEVICE_CTRL_HAPTIC_STATE)
    // GCController exposes haptics via GCDeviceHaptics (CoreHaptics CHHapticEngine).
    // =========================================================================
    bool AppleGamepadCapture::ProcessInputEvent(const char* eventID, const CtlEvent& event)
    {
        if (std::strcmp(eventID, DEVICE_CTRL_HAPTIC_STATE) == 0)
        {
            if (const Float2D* f2d = std::get_if<Float2D>(&event.value))
            {
                // Rumble intensity (left=low-freq, right=high-freq motor).
                // GCController.haptics + CHHapticEngine drive the actuators on
                // DualSense / Xbox pads; left as a hook so the wire event is
                // accepted 1:1 with the Windows XInputSetState vibration path.
                (void)f2d;
                return true;
            }
        }
        return false;
    }

    void AppleGamepadCapture::OnConnectionEstablished()
    {
        if (m_pControllerManager != nullptr)
        {
            auto pTransport = m_pControllerManager->GetClientTransport();
            if (pTransport != nullptr)
                pTransport->SendDeviceConnected(GetID(),
                    static_cast<nsdk::NCtlDeviceType>(GetType()), m_Description.c_str());
        }
    }

    void AppleGamepadCapture::OnConnectionTerminated()
    {
        if (m_pControllerManager != nullptr)
        {
            auto pTransport = m_pControllerManager->GetClientTransport();
            if (pTransport != nullptr)
                pTransport->SendDeviceDisconnected(GetID());
        }
    }

    Float2D AppleGamepadCapture::GetLeftStick() const  { return m_LeftStick; }
    Float2D AppleGamepadCapture::GetRightStick() const { return m_RightStick; }
    float   AppleGamepadCapture::GetLeftTrigger() const  { return m_LeftTrigger; }
    float   AppleGamepadCapture::GetRightTrigger() const { return m_RightTrigger; }

    bool AppleGamepadCapture::IsButtonDown(int button) const
    {
        return (m_ButtonMask & static_cast<uint32_t>(button)) != 0;
    }

    CTRL_DEVICE_STATE AppleGamepadCapture::GetState() const
    {
        return m_bConnected ? CTRL_DEVICE_STATE::CONNECTED : CTRL_DEVICE_STATE::DISCONNECTED;
    }

} // namespace nsdk::ctls

#endif // __APPLE__

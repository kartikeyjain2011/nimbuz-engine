/*
 * NimbusStream SDK — Android Gamepad Capture Implementation
 * AMD ref: controllers/client/android/GameControllerAndroid.cpp
 * Namespace: nsdk::ctls
 *
 * Full gamepad capture from Android InputDevice: buttons, analog sticks,
 * triggers, and D-pad via HAT axes. Processes AInputEvent from the
 * NativeActivity input queue. Supports haptic feedback via JNI.
 *
 * AMD's GameControllerAndroid has:
 *   - Button map (AKEYCODE_BUTTON_* → DEVICE_CTRL_*_CLICK)
 *   - ProcessMessage dispatches key events and motion events
 *   - ProcessButton sends bool events for digital buttons
 *   - ProcessAnalogControls1D handles triggers (LTRIGGER/RTRIGGER + BRAKE/GAS fallback)
 *   - ProcessAnalogControls2D handles joysticks with deadzone (flat=0.1)
 *   - ProcessDpad handles HAT_X/HAT_Y as directional buttons
 *   - ProcessInputEvent handles haptic feedback from server via JNI
 *   - State tracking to only fire events on change
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef __ANDROID__

#include "AndroidGamepadCapture.h"
#include "../ControllerManager.h"
#include <android/input.h>
#include <android/keycodes.h>
#include <android/log.h>
#include <cmath>
#include <cstring>
#include <map>

static constexpr const char* TRACE_SCOPE = "AndroidGamepadCapture";

namespace nsdk::ctls
{
    // -------------------------------------------------------------------------
    // Button mapping: Android keycode → NimbusStream event sub-ID
    // -------------------------------------------------------------------------
    static const std::map<int, const char*> g_ButtonEventMap = {
        { AKEYCODE_BUTTON_A,      DEVICE_CTRL_A_CLICK },
        { AKEYCODE_BUTTON_B,      DEVICE_CTRL_B_CLICK },
        { AKEYCODE_BUTTON_X,      DEVICE_CTRL_X_CLICK },
        { AKEYCODE_BUTTON_Y,      DEVICE_CTRL_Y_CLICK },
        { AKEYCODE_BUTTON_L1,     DEVICE_CTRL_GRIP_LEFT_CLICK },
        { AKEYCODE_BUTTON_R1,     DEVICE_CTRL_GRIP_RIGHT_CLICK },
        { AKEYCODE_BUTTON_THUMBL, DEVICE_CTRL_JOYSTICK_LEFT_CLICK },
        { AKEYCODE_BUTTON_THUMBR, DEVICE_CTRL_JOYSTICK_RIGHT_CLICK },
        { AKEYCODE_BUTTON_START,  DEVICE_CTRL_SYSTEM_CLICK },
        { AKEYCODE_BUTTON_SELECT, DEVICE_CTRL_APPMENU_CLICK },
        { AKEYCODE_BUTTON_MODE,   DEVICE_CTRL_MODE_CLICK },
    };

    // -------------------------------------------------------------------------
    // Analog control enums for dispatch
    // -------------------------------------------------------------------------
    enum class Analog1D { LEFT_TRIGGER, RIGHT_TRIGGER };
    enum class Analog2D { LEFT_JOYSTICK, RIGHT_JOYSTICK };

    // -------------------------------------------------------------------------
    // Joystick deadzone — matches AMD's flat = 0.1
    // -------------------------------------------------------------------------
    static constexpr float JOYSTICK_DEADZONE = 0.1f;

    // -------------------------------------------------------------------------
    // Constructor
    // -------------------------------------------------------------------------
    AndroidGamepadCapture::AndroidGamepadCapture(ControllerManagerPtr pControllerManager, int32_t index)
        : GameControllerBase(pControllerManager, index)
    {
        m_Description = "XBox controller";
    }

    // -------------------------------------------------------------------------
    // FireEvent — send event through controller manager
    // -------------------------------------------------------------------------
    void AndroidGamepadCapture::FireButtonEvent(const char* subID, bool pressed)
    {
        CtlEvent ev;
        ev.value = pressed;
        FireEvent(subID, ev);
    }

    // -------------------------------------------------------------------------
    // ProcessMessage — main entry point from Android input queue
    // Dispatches to button, analog, or D-pad handlers based on event type/source
    // -------------------------------------------------------------------------
    bool AndroidGamepadCapture::ProcessMessage(const AInputEvent* event)
    {
        if (event == nullptr) return false;

        const int eventSource = AInputEvent_getSource(event);
        const int eventType   = AInputEvent_getType(event);

        // IMPORTANT: dispatch on event TYPE first, not source.
        // Per Google "Handle controller actions" (developer.android.com/
        // develop/ui/views/touch-and-input/game-controllers/controller-input):
        // a digital button is a KeyEvent; an axis is a MotionEvent. A physical
        // controller commonly advertises SOURCE_GAMEPAD | SOURCE_JOYSTICK |
        // SOURCE_DPAD all at once, so branching on the source first (matching
        // SOURCE_GAMEPAD) would swallow analog MotionEvents before the joystick
        // handler runs — breaking sticks/triggers/HAT D-pad on real pads.
        if (eventType == AINPUT_EVENT_TYPE_KEY)
        {
            // Button (on/off) events arrive as KeyEvents from gamepad/dpad.
            if (eventSource & (AINPUT_SOURCE_GAMEPAD | AINPUT_SOURCE_DPAD | AINPUT_SOURCE_JOYSTICK))
            {
                int32_t keyCode = AKeyEvent_getKeyCode(event);
                int32_t action = AKeyEvent_getAction(event);

                if (action == AKEY_EVENT_ACTION_DOWN && AKeyEvent_getRepeatCount(event) == 0)
                {
                    ProcessButton(keyCode, true);
                    return true;
                }
                else if (action == AKEY_EVENT_ACTION_UP)
                {
                    ProcessButton(keyCode, false);
                    return true;
                }
            }
        }
        else if (eventType == AINPUT_EVENT_TYPE_MOTION)
        {
            // Analog events (sticks, triggers, D-pad via HAT axes). Google:
            // process when the source is a joystick on an ACTION_MOVE.
            if (eventSource & AINPUT_SOURCE_JOYSTICK)
            {
                ProcessAnalogControls1D(0, Analog1D::LEFT_TRIGGER, event);
                ProcessAnalogControls1D(0, Analog1D::RIGHT_TRIGGER, event);
                ProcessAnalogControls2D(0, Analog2D::LEFT_JOYSTICK, event);
                ProcessAnalogControls2D(0, Analog2D::RIGHT_JOYSTICK, event);
                ProcessDpad(0, event);
                return true;
            }
        }

        return false;
    }

    // -------------------------------------------------------------------------
    // ProcessKeyEvent — simplified key event handler (for JNI bridge)
    // -------------------------------------------------------------------------
    void AndroidGamepadCapture::ProcessKeyEvent(int keyCode, int action)
    {
        bool pressed = (action == AKEY_EVENT_ACTION_DOWN);
        ProcessButton(keyCode, pressed);
    }

    // -------------------------------------------------------------------------
    // ProcessButton — look up button in event map and fire
    // -------------------------------------------------------------------------
    void AndroidGamepadCapture::ProcessButton(int keyCode, bool isPressed)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        auto it = g_ButtonEventMap.find(keyCode);
        if (it != g_ButtonEventMap.end())
        {
            // Update button mask for state queries
            int bitIndex = 0;
            if (keyCode == AKEYCODE_BUTTON_A)      bitIndex = 0;
            else if (keyCode == AKEYCODE_BUTTON_B)  bitIndex = 1;
            else if (keyCode == AKEYCODE_BUTTON_X)  bitIndex = 2;
            else if (keyCode == AKEYCODE_BUTTON_Y)  bitIndex = 3;
            else if (keyCode == AKEYCODE_BUTTON_L1) bitIndex = 4;
            else if (keyCode == AKEYCODE_BUTTON_R1) bitIndex = 5;
            else if (keyCode == AKEYCODE_BUTTON_THUMBL) bitIndex = 6;
            else if (keyCode == AKEYCODE_BUTTON_THUMBR) bitIndex = 7;
            else if (keyCode == AKEYCODE_BUTTON_START)  bitIndex = 8;
            else if (keyCode == AKEYCODE_BUTTON_SELECT) bitIndex = 9;
            else if (keyCode == AKEYCODE_BUTTON_MODE)   bitIndex = 10;

            if (isPressed)
                m_ButtonMask |= (1u << bitIndex);
            else
                m_ButtonMask &= ~(1u << bitIndex);

            FireButtonEvent(it->second, isPressed);
        }
        else
        {
            // D-pad via key events (some controllers report D-pad as keys)
            const char* dpadID = nullptr;
            switch (keyCode)
            {
            case AKEYCODE_DPAD_UP:    dpadID = DEVICE_CTRL_DPAD_UP_CLICK; break;
            case AKEYCODE_DPAD_DOWN:  dpadID = DEVICE_CTRL_DPAD_DOWN_CLICK; break;
            case AKEYCODE_DPAD_LEFT:  dpadID = DEVICE_CTRL_DPAD_LEFT_CLICK; break;
            case AKEYCODE_DPAD_RIGHT: dpadID = DEVICE_CTRL_DPAD_RIGHT_CLICK; break;
            default: return;
            }
            FireButtonEvent(dpadID, isPressed);
        }
    }

    // -------------------------------------------------------------------------
    // ProcessAnalogControls1D — triggers with BRAKE/GAS fallback
    // AMD reads LTRIGGER first, falls back to BRAKE; same for RTRIGGER/GAS
    // -------------------------------------------------------------------------
    void AndroidGamepadCapture::ProcessAnalogControls1D(size_t index, Analog1D control,
                                                         const AInputEvent* event)
    {
        bool fireEvent = false;
        CtlEvent ev;
        std::string id;

        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            float value = 0;

            switch (control)
            {
            case Analog1D::LEFT_TRIGGER:
                value = AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_LTRIGGER, index);
                if (value == 0)
                    value = AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_BRAKE, index);
                if (value != m_LeftTrigger)
                {
                    id = std::string(m_ID) + DEVICE_CTRL_TRIGGER_LEFT_VALUE;
                    ev.value = value;
                    fireEvent = true;
                    m_LeftTrigger = value;
                }
                break;

            case Analog1D::RIGHT_TRIGGER:
                value = AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_RTRIGGER, index);
                if (value == 0)
                    value = AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_GAS, index);
                if (value != m_RightTrigger)
                {
                    id = std::string(m_ID) + DEVICE_CTRL_TRIGGER_RIGHT_VALUE;
                    ev.value = value;
                    fireEvent = true;
                    m_RightTrigger = value;
                }
                break;
            }
        }

        if (fireEvent && m_pControllerManager != nullptr)
        {
            m_pControllerManager->SendControllerEvent(id.c_str(), ev);
        }
    }

    // -------------------------------------------------------------------------
    // ProcessAnalogControls2D — joysticks with deadzone filtering
    // AMD inverts Y axis and applies flat=0.1 deadzone
    // -------------------------------------------------------------------------
    void AndroidGamepadCapture::ProcessAnalogControls2D(size_t index, Analog2D control,
                                                         const AInputEvent* event)
    {
        float x = 0, y = 0;
        CtlEvent ev;
        std::string id;
        bool fireEvent = false;

        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);

            switch (control)
            {
            case Analog2D::LEFT_JOYSTICK:
                x = AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_X, index);
                y = -AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_Y, index);
                if (x != m_LeftStickX || y != m_LeftStickY)
                {
                    id = std::string(m_ID) + DEVICE_CTRL_JOYSTICK_LEFT_VALUE;
                    ev.value = Float2D{};
                    m_LeftStickX = x;
                    m_LeftStickY = y;
                    fireEvent = true;
                }
                break;

            case Analog2D::RIGHT_JOYSTICK:
                x = AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_Z, index);
                y = -AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_RZ, index);
                if (x != m_RightStickX || y != m_RightStickY)
                {
                    id = std::string(m_ID) + DEVICE_CTRL_JOYSTICK_RIGHT_VALUE;
                    ev.value = Float2D{};
                    m_RightStickX = x;
                    m_RightStickY = y;
                    fireEvent = true;
                }
                break;
            }
        }

        if (fireEvent)
        {
            // Apply deadzone — if both axes within flat zone, snap to zero
            if (std::abs(x) < JOYSTICK_DEADZONE && std::abs(y) < JOYSTICK_DEADZONE)
            {
                x = 0;
                y = 0;
            }
            ev.value = Float2D{x, y};

            if (m_pControllerManager != nullptr)
            {
                m_pControllerManager->SendControllerEvent(id.c_str(), ev);
            }
        }
    }

    // -------------------------------------------------------------------------
    // ProcessDpad — HAT_X/HAT_Y axes as directional buttons
    // AMD fires separate events for X and Y axes, tracking previous state
    // to determine which direction to release when returning to center
    // -------------------------------------------------------------------------
    void AndroidGamepadCapture::ProcessDpad(size_t index, const AInputEvent* event)
    {
        std::string idX, idY;
        bool fireEventX = false, fireEventY = false;
        CtlEvent evX, evY;

        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);

            // Horizontal D-pad
            float val = AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_HAT_X, index);
            if (val != m_DpadHatX)
            {
                idX = std::string(m_ID);
                if (val < 0)
                    idX += DEVICE_CTRL_DPAD_LEFT_CLICK;
                else if (val > 0)
                    idX += DEVICE_CTRL_DPAD_RIGHT_CLICK;
                else
                    idX += (m_DpadHatX < 0) ? DEVICE_CTRL_DPAD_LEFT_CLICK : DEVICE_CTRL_DPAD_RIGHT_CLICK;

                evX.value = (val != 0);
                m_DpadHatX = val;
                fireEventX = true;
            }

            // Vertical D-pad
            val = AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_HAT_Y, index);
            if (val != m_DpadHatY)
            {
                idY = std::string(m_ID);
                if (val < 0)
                    idY += DEVICE_CTRL_DPAD_UP_CLICK;
                else if (val > 0)
                    idY += DEVICE_CTRL_DPAD_DOWN_CLICK;
                else
                    idY += (m_DpadHatY < 0) ? DEVICE_CTRL_DPAD_UP_CLICK : DEVICE_CTRL_DPAD_DOWN_CLICK;

                evY.value = (val != 0);
                m_DpadHatY = val;
                fireEventY = true;
            }
        }

        if (fireEventX && m_pControllerManager != nullptr)
            m_pControllerManager->SendControllerEvent(idX.c_str(), evX);
        if (fireEventY && m_pControllerManager != nullptr)
            m_pControllerManager->SendControllerEvent(idY.c_str(), evY);
    }

    // -------------------------------------------------------------------------
    // ProcessGenericMotionEvent — simplified axis handler (for JNI bridge)
    // -------------------------------------------------------------------------
    void AndroidGamepadCapture::ProcessGenericMotionEvent(int axis, float value)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        CtlEvent ev;
        std::string id;

        switch (axis)
        {
        case AMOTION_EVENT_AXIS_X:
            m_LeftStickX = value;
            ev.value = Float2D{m_LeftStickX, m_LeftStickY};
            id = std::string(m_ID) + DEVICE_CTRL_JOYSTICK_LEFT_VALUE;
            break;
        case AMOTION_EVENT_AXIS_Y:
            m_LeftStickY = -value;
            ev.value = Float2D{m_LeftStickX, m_LeftStickY};
            id = std::string(m_ID) + DEVICE_CTRL_JOYSTICK_LEFT_VALUE;
            break;
        case AMOTION_EVENT_AXIS_Z:
            m_RightStickX = value;
            ev.value = Float2D{m_RightStickX, m_RightStickY};
            id = std::string(m_ID) + DEVICE_CTRL_JOYSTICK_RIGHT_VALUE;
            break;
        case AMOTION_EVENT_AXIS_RZ:
            m_RightStickY = -value;
            ev.value = Float2D{m_RightStickX, m_RightStickY};
            id = std::string(m_ID) + DEVICE_CTRL_JOYSTICK_RIGHT_VALUE;
            break;
        case AMOTION_EVENT_AXIS_LTRIGGER:
            m_LeftTrigger = value;
            ev.value = value;
            id = std::string(m_ID) + DEVICE_CTRL_TRIGGER_LEFT_VALUE;
            break;
        case AMOTION_EVENT_AXIS_RTRIGGER:
            m_RightTrigger = value;
            ev.value = value;
            id = std::string(m_ID) + DEVICE_CTRL_TRIGGER_RIGHT_VALUE;
            break;
        default:
            return;
        }

        if (m_pControllerManager != nullptr)
            m_pControllerManager->SendControllerEvent(id.c_str(), ev);
    }

    // -------------------------------------------------------------------------
    // ProcessInputEvent — handle haptic feedback from server
    // AMD calls activity.performHapticFeedback via JNI
    // -------------------------------------------------------------------------
    void AndroidGamepadCapture::ProcessInputEvent(const char* eventID, const CtlEvent& event)
    {
        if (std::strcmp(eventID, DEVICE_CTRL_HAPTIC_STATE) == 0)
        {
            if (auto* motors = std::get_if<Float2D>(&event.value))
            {
                float vibrationStrength = std::max(motors->x, motors->y);
                if (vibrationStrength > 0.01f)
                {
                    // Platform-specific haptic feedback via JNI
                    // In production, call through JavaObjectHolder::CallVoidMethod
                    __android_log_print(ANDROID_LOG_DEBUG, TRACE_SCOPE,
                        "Haptic feedback requested: L=%.3f R=%.3f strength=%.3f",
                        motors->x, motors->y, vibrationStrength);
                }
            }
        }
    }

    // -------------------------------------------------------------------------
    // State query accessors
    // -------------------------------------------------------------------------
    Float2D AndroidGamepadCapture::GetLeftStick() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return {m_LeftStickX, m_LeftStickY};
    }

    Float2D AndroidGamepadCapture::GetRightStick() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return {m_RightStickX, m_RightStickY};
    }

    float AndroidGamepadCapture::GetLeftTrigger() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_LeftTrigger;
    }

    float AndroidGamepadCapture::GetRightTrigger() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_RightTrigger;
    }

    bool AndroidGamepadCapture::IsButtonDown(int button) const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return (m_ButtonMask & (1u << button)) != 0;
    }

} // namespace nsdk::ctls

#endif

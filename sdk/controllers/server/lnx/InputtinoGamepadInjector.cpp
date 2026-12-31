/*
 * NimbusStream SDK — Enterprise Gamepad Injector (inputtino)
 *
 * Implementation verified against actual inputtino source:
 *   https://raw.githubusercontent.com/games-on-whales/inputtino/stable/include/inputtino/input.hpp
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef NSDK_USE_INPUTTINO

#include "InputtinoGamepadInjector.h"
#include "NLog.h"

namespace
{
    static constexpr const char* LOG_TAG = "InputtinoGamepad";
}

namespace nsdk::ctls::svr
{
    InputtinoGamepadInjector::InputtinoGamepadInjector(int gamepadIndex, ControllerType type)
        : m_gamepadIndex(gamepadIndex)
        , m_type(type)
    {
    }

    InputtinoGamepadInjector::~InputtinoGamepadInjector()
    {
        DestroyDevice();
    }

    bool InputtinoGamepadInjector::CreateDevice()
    {
        if (m_created.load()) return true;

        switch (m_type)
        {
        case ControllerType::PS5:
        {
            // Per input.hpp: static Result<PS5Joypad> PS5Joypad::create(DeviceDefinition)
            auto result = inputtino::PS5Joypad::create();
            if (result)
            {
                m_joypad.emplace<inputtino::PS5Joypad>(std::move(*result));
                auto* ps5 = GetPS5();
                if (ps5 && m_rumbleCallback)
                    ps5->set_on_rumble(m_rumbleCallback);
                if (ps5 && m_ledCallback)
                    ps5->set_on_led(m_ledCallback);
                if (ps5 && m_triggerEffectCallback)
                    ps5->set_on_trigger_effect(m_triggerEffectCallback);
                NLog::Info(LOG_TAG, "PS5 DualSense created via UHID (index=%d)", m_gamepadIndex);
            }
            else
            {
                NLog::Error(LOG_TAG, "Failed to create PS5Joypad (index=%d)", m_gamepadIndex);
                return false;
            }
            break;
        }
        case ControllerType::XBOX:
        {
            // Per input.hpp: static Result<XboxOneJoypad> XboxOneJoypad::create(DeviceDefinition)
            auto result = inputtino::XboxOneJoypad::create();
            if (result)
            {
                m_joypad.emplace<inputtino::XboxOneJoypad>(std::move(*result));
                auto* xbox = std::get_if<inputtino::XboxOneJoypad>(&m_joypad);
                if (xbox && m_rumbleCallback)
                    xbox->set_on_rumble(m_rumbleCallback);
                NLog::Info(LOG_TAG, "Xbox One controller created via uinput (index=%d)", m_gamepadIndex);
            }
            else
            {
                NLog::Error(LOG_TAG, "Failed to create XboxOneJoypad (index=%d)", m_gamepadIndex);
                return false;
            }
            break;
        }
        case ControllerType::SWITCH:
        {
            // Per input.hpp: static Result<SwitchJoypad> SwitchJoypad::create(DeviceDefinition)
            auto result = inputtino::SwitchJoypad::create();
            if (result)
            {
                m_joypad.emplace<inputtino::SwitchJoypad>(std::move(*result));
                auto* sw = std::get_if<inputtino::SwitchJoypad>(&m_joypad);
                if (sw && m_rumbleCallback)
                    sw->set_on_rumble(m_rumbleCallback);
                NLog::Info(LOG_TAG, "Switch Pro controller created via uinput (index=%d)", m_gamepadIndex);
            }
            else
            {
                NLog::Error(LOG_TAG, "Failed to create SwitchJoypad (index=%d)", m_gamepadIndex);
                return false;
            }
            break;
        }
        }

        m_created.store(true);
        return true;
    }

    void InputtinoGamepadInjector::DestroyDevice()
    {
        if (!m_created.exchange(false)) return;
        m_joypad = std::monostate{};
        NLog::Info(LOG_TAG, "Joypad destroyed (index=%d)", m_gamepadIndex);
    }

    inputtino::Joypad* InputtinoGamepadInjector::GetJoypad()
    {
        if (auto* ps5 = std::get_if<inputtino::PS5Joypad>(&m_joypad)) return ps5;
        if (auto* xbox = std::get_if<inputtino::XboxOneJoypad>(&m_joypad)) return xbox;
        if (auto* sw = std::get_if<inputtino::SwitchJoypad>(&m_joypad)) return sw;
        return nullptr;
    }

    inputtino::PS5Joypad* InputtinoGamepadInjector::GetPS5()
    {
        return std::get_if<inputtino::PS5Joypad>(&m_joypad);
    }

    // ── Common Joypad interface ──────────────────────────────────────

    void InputtinoGamepadInjector::SetButtons(unsigned int buttonMask)
    {
        // Same bits as ours, except that inputtino has the touchpad click at
        // Joypad::TOUCHPAD_FLAG.
        if (buttonMask & 0x0800u)
            buttonMask = (buttonMask & ~0x0800u) | 0x100000u;
        auto* jp = GetJoypad();
        if (jp) jp->set_pressed_buttons(buttonMask);
    }

    void InputtinoGamepadInjector::SetTriggers(int16_t left, int16_t right)
    {
        auto* jp = GetJoypad();
        if (jp) jp->set_triggers(left, right);
    }

    void InputtinoGamepadInjector::SetStick(inputtino::Joypad::STICK_POSITION pos, short x, short y)
    {
        auto* jp = GetJoypad();
        if (jp) jp->set_stick(pos, x, y);
    }

    void InputtinoGamepadInjector::SetOnRumble(RumbleCallback callback)
    {
        m_rumbleCallback = std::move(callback);
        // If already created, register now
        if (auto* ps5 = GetPS5()) ps5->set_on_rumble(m_rumbleCallback);
        else if (auto* xbox = std::get_if<inputtino::XboxOneJoypad>(&m_joypad)) xbox->set_on_rumble(m_rumbleCallback);
        else if (auto* sw = std::get_if<inputtino::SwitchJoypad>(&m_joypad)) sw->set_on_rumble(m_rumbleCallback);
    }

    // ── PS5 DualSense specific ──────────────────────────────────────

    void InputtinoGamepadInjector::PS5_PlaceFinger(int fingerNr, uint16_t x, uint16_t y)
    {
        // Per input.hpp: void place_finger(int finger_nr, uint16_t x, uint16_t y)
        // touchpad_width = 1920, touchpad_height = 1080
        auto* ps5 = GetPS5();
        if (ps5) ps5->place_finger(fingerNr, x, y);
    }

    void InputtinoGamepadInjector::PS5_ReleaseFinger(int fingerNr)
    {
        auto* ps5 = GetPS5();
        if (ps5) ps5->release_finger(fingerNr);
    }

    void InputtinoGamepadInjector::PS5_SetMotion(
        inputtino::PS5Joypad::MOTION_TYPE type, float x, float y, float z)
    {
        // Per input.hpp: void set_motion(MOTION_TYPE type, float x, float y, float z)
        // ACCELERATION = 0x01 (m/s^2 inclusive of gravity)
        // GYROSCOPE = 0x02 (deg/s)
        // Axis convention follows SDL3: https://github.com/libsdl-org/SDL/blob/...SDL_sensor.h
        auto* ps5 = GetPS5();
        if (ps5) ps5->set_motion(type, x, y, z);
    }

    void InputtinoGamepadInjector::PS5_SetBattery(
        inputtino::PS5Joypad::BATTERY_STATE state, int percentage)
    {
        // Per input.hpp: void set_battery(BATTERY_STATE state, int percentage)
        auto* ps5 = GetPS5();
        if (ps5) ps5->set_battery(state, percentage);
    }

    void InputtinoGamepadInjector::PS5_SetOnLED(LEDCallback callback)
    {
        m_ledCallback = std::move(callback);
        auto* ps5 = GetPS5();
        if (ps5) ps5->set_on_led(m_ledCallback);
    }

    void InputtinoGamepadInjector::PS5_SetOnTriggerEffect(TriggerEffectCallback callback)
    {
        m_triggerEffectCallback = std::move(callback);
        auto* ps5 = GetPS5();
        if (ps5) ps5->set_on_trigger_effect(m_triggerEffectCallback);
    }

} // namespace nsdk::ctls::svr

#endif // NSDK_USE_INPUTTINO

/*
 * NimbusStream SDK — Enterprise Gamepad Injector (inputtino)
 *
 * Verified against actual inputtino API:
 *   https://raw.githubusercontent.com/games-on-whales/inputtino/stable/include/inputtino/input.hpp
 *
 * inputtino has separate classes per controller type:
 *   - PS5Joypad (DualSense via UHID — adaptive triggers, touchpad, LED, gyro, rumble)
 *   - XboxOneJoypad (Xbox One via uinput — rumble)
 *   - SwitchJoypad (Nintendo Switch Pro via uinput — rumble)
 *
 * Key API differences from what I initially guessed:
 *   - No generic Joypad::create(type, caps) — each type has its own ::create()
 *   - set_triggers(int16_t left, int16_t right) — both triggers in one call
 *   - set_stick(STICK_POSITION, short x, short y)
 *   - PS5 touchpad: place_finger(int, uint16_t x, uint16_t y) — pixel coords 0-1920/0-1080
 *   - PS5 motion: set_motion(MOTION_TYPE, float x, float y, float z)
 *   - PS5 battery: set_battery(BATTERY_STATE, int percentage)
 *   - PS5 LED: set_on_led(callback) — game sets LED, callback fires
 *   - PS5 adaptive triggers: set_on_trigger_effect(callback) — game sets effect, callback fires
 *   - Rumble: set_on_rumble(callback) — game sends rumble, callback fires
 *
 * Build: cmake -DNSDK_USE_INPUTTINO=ON ..
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef NSDK_USE_INPUTTINO

#include <inputtino/input.hpp>
#include <memory>
#include <functional>
#include <atomic>
#include <variant>

namespace nsdk::ctls::svr
{
    class InputtinoGamepadInjector
    {
    public:
        enum class ControllerType { PS5, XBOX, SWITCH };

        InputtinoGamepadInjector(int gamepadIndex = 0,
                                  ControllerType type = ControllerType::PS5);
        ~InputtinoGamepadInjector();

        bool CreateDevice();
        void DestroyDevice();
        bool IsCreated() const noexcept { return m_created.load(); }

        // ── Common Joypad interface (all controller types) ───────────
        // Per inputtino Joypad base class:
        //   set_pressed_buttons(unsigned int) — bitmask of CONTROLLER_BTN
        //   set_triggers(int16_t left, int16_t right)
        //   set_stick(STICK_POSITION, short x, short y)
        void SetButtons(unsigned int buttonMask);
        void SetTriggers(int16_t left, int16_t right);
        void SetStick(inputtino::Joypad::STICK_POSITION pos, short x, short y);

        // ── Rumble callback (all types) ──────────────────────────────
        using RumbleCallback = std::function<void(int lowFreq, int highFreq)>;
        void SetOnRumble(RumbleCallback callback);

        // ── PS5 DualSense specific ──────────────────────────────────
        // Per PS5Joypad API (verified against input.hpp):
        void PS5_PlaceFinger(int fingerNr, uint16_t x, uint16_t y);
        void PS5_ReleaseFinger(int fingerNr);
        void PS5_SetMotion(inputtino::PS5Joypad::MOTION_TYPE type, float x, float y, float z);
        void PS5_SetBattery(inputtino::PS5Joypad::BATTERY_STATE state, int percentage);

        // PS5 callbacks — game sends these TO the controller, we forward to browser
        using LEDCallback = std::function<void(int r, int g, int b)>;
        using TriggerEffectCallback = std::function<void(const inputtino::PS5Joypad::TriggerEffect&)>;
        void PS5_SetOnLED(LEDCallback callback);
        void PS5_SetOnTriggerEffect(TriggerEffectCallback callback);

        int GetGamepadIndex() const noexcept { return m_gamepadIndex; }
        ControllerType GetType() const noexcept { return m_type; }

        // ── W3C Gamepad API → inputtino button mapping ──────────────
        // Verified against inputtino input.hpp CONTROLLER_BTN enum
        // and W3C standard gamepad mapping (Chromium source)
        static constexpr unsigned int W3C_TO_INPUTTINO[19] = {
            0x1000,   // W3C[0]  A/Cross      → Joypad::A
            0x2000,   // W3C[1]  B/Circle     → Joypad::B
            0x4000,   // W3C[2]  X/Square     → Joypad::X
            0x8000,   // W3C[3]  Y/Triangle   → Joypad::Y
            0x0100,   // W3C[4]  L1/LB        → Joypad::LEFT_BUTTON
            0x0200,   // W3C[5]  R1/RB        → Joypad::RIGHT_BUTTON
            0,        // W3C[6]  L2/LT        → triggers (set_triggers, not buttons)
            0,        // W3C[7]  R2/RT        → triggers (set_triggers, not buttons)
            0x0020,   // W3C[8]  Select/Share → Joypad::BACK
            0x0010,   // W3C[9]  Start/Options→ Joypad::START
            0x0040,   // W3C[10] L3           → Joypad::LEFT_STICK
            0x0080,   // W3C[11] R3           → Joypad::RIGHT_STICK
            0x0001,   // W3C[12] D-Up         → Joypad::DPAD_UP
            0x0002,   // W3C[13] D-Down       → Joypad::DPAD_DOWN
            0x0004,   // W3C[14] D-Left       → Joypad::DPAD_LEFT
            0x0008,   // W3C[15] D-Right      → Joypad::DPAD_RIGHT
            0x0400,   // W3C[16] Guide/PS     → Joypad::HOME
            0x100000, // W3C[17] Touchpad     → Joypad::TOUCHPAD_FLAG
            0x200000, // W3C[18] Mute/Misc    → Joypad::MISC_FLAG
        };

        // Convert array of W3C button pressed states to inputtino bitmask
        static unsigned int W3CButtonsToBitmask(const bool* pressed, int count) {
            unsigned int mask = 0;
            for (int i = 0; i < count && i < 19; i++) {
                if (pressed[i]) mask |= W3C_TO_INPUTTINO[i];
            }
            return mask;
        }

    private:
        int                         m_gamepadIndex;
        ControllerType              m_type;
        std::atomic<bool>           m_created{false};
        RumbleCallback              m_rumbleCallback;
        LEDCallback                 m_ledCallback;
        TriggerEffectCallback       m_triggerEffectCallback;

        // Actual inputtino joypad — variant because each type is a different class
        std::variant<
            std::monostate,
            inputtino::PS5Joypad,
            inputtino::XboxOneJoypad,
            inputtino::SwitchJoypad
        > m_joypad;

        // Helper to get the base Joypad pointer
        inputtino::Joypad* GetJoypad();
        inputtino::PS5Joypad* GetPS5();
    };

} // namespace nsdk::ctls::svr

#endif // NSDK_USE_INPUTTINO

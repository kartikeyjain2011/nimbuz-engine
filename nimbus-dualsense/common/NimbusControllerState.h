#pragma once

#include <cstdint>

namespace nimbus::controller
{
    struct TouchState
    {
        bool active = false;
        uint8_t id = 0;
        uint16_t x = 0;
        uint16_t y = 0;
    };

    struct IMUState
    {
        int16_t gyroX = 0;
        int16_t gyroY = 0;
        int16_t gyroZ = 0;
        int16_t accelX = 0;
        int16_t accelY = 0;
        int16_t accelZ = 0;
        uint32_t sensorTimestampRaw = 0;
    };

    enum class BatteryCharge : uint8_t
    {
        Discharging = 0,
        Charging    = 1,
        Full        = 2,
        Unknown     = 255
    };

    struct BatteryState
    {
        uint8_t percent = 0;
        BatteryCharge charge = BatteryCharge::Unknown;
    };

    // Device-independent pad state. Raw HID stays in the parser.
    // Stick bytes keep native 8-bit DualSense units (center 0x80).
    // Float helpers are derived, never stored as the source of truth.
    struct NimbusControllerState
    {
        uint64_t timestampUs = 0;
        uint64_t t1CaptureUs = 0;
        uint64_t t2NormalizedUs = 0;
        uint64_t t3EncodedUs = 0;
        uint32_t deviceId = 0;
        uint32_t sequence = 0;
        bool connected = false;

        uint8_t leftStickX = 0x80;
        uint8_t leftStickY = 0x80;
        uint8_t rightStickX = 0x80;
        uint8_t rightStickY = 0x80;
        uint8_t l2 = 0;
        uint8_t r2 = 0;

        bool dpadUp = false;
        bool dpadDown = false;
        bool dpadLeft = false;
        bool dpadRight = false;

        bool cross = false;
        bool circle = false;
        bool square = false;
        bool triangle = false;
        bool l1 = false;
        bool r1 = false;
        bool l3 = false;
        bool r3 = false;
        bool create = false;
        bool options = false;
        bool ps = false;
        bool touchpad = false;
        bool mute = false;

        TouchState touch1;
        TouchState touch2;
        IMUState imu;
        BatteryState battery;
    };

    inline void Neutralize(NimbusControllerState& state) noexcept
    {
        const uint32_t deviceId = state.deviceId;
        const uint64_t timestampUs = state.timestampUs;
        state = NimbusControllerState{};
        state.deviceId = deviceId;
        state.timestampUs = timestampUs;
        state.connected = false;
        state.leftStickX = state.leftStickY = 0x80;
        state.rightStickX = state.rightStickY = 0x80;
    }

    inline float StickToUnit(uint8_t value) noexcept
    {
        return (static_cast<float>(value) - 128.0f) / 127.0f;
    }

    inline float TriggerToUnit(uint8_t value) noexcept
    {
        return static_cast<float>(value) / 255.0f;
    }
}

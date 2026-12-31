#pragma once

#include "../../common/NimbusControllerError.h"

#include <cstddef>
#include <cstdint>

namespace nimbus::controller
{
    struct NimbusHapticCommand
    {
        uint8_t leftMotor = 0;
        uint8_t rightMotor = 0;
        bool valid = false;
    };

    struct LightbarCommand
    {
        uint8_t r = 0;
        uint8_t g = 0;
        uint8_t b = 0;
        bool valid = false;
    };

    struct AdaptiveTriggerCommand
    {
        uint8_t mode = 0;
        uint8_t data[10]{};
        bool valid = false;
    };

    struct NimbusOutputCommand
    {
        NimbusHapticCommand haptics;
        LightbarCommand lightbar;
        AdaptiveTriggerCommand leftTrigger;
        AdaptiveTriggerCommand rightTrigger;
    };

    NimbusControllerError ParseDualSenseUsbOutputReport(
        const uint8_t* data,
        size_t size,
        NimbusOutputCommand* out) noexcept;
}

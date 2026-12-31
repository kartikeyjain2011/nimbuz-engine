#include "DualSenseOutputParser.h"
#include "DualSenseIds.h"

namespace nimbus::controller
{
    NimbusControllerError ParseDualSenseUsbOutputReport(
        const uint8_t* data,
        size_t size,
        NimbusOutputCommand* out) noexcept
    {
        if (!out)
            return NimbusControllerError::MalformedPacket;
        *out = NimbusOutputCommand{};
        if (!data || size != kUsbOutputReportSize || data[0] != kUsbOutputReportId)
            return NimbusControllerError::InvalidReport;

        constexpr uint8_t kValidVibration = 1u << 0;
        constexpr uint8_t kValidLightbar  = 1u << 2;

        if ((data[1] & kValidVibration) != 0)
        {
            out->haptics.rightMotor = data[3];
            out->haptics.leftMotor = data[4];
            out->haptics.valid = true;
        }

        // common.valid_flag1 is data[2]; lightbar enable is bit 2.
        if ((data[2] & kValidLightbar) != 0)
        {
            out->lightbar.r = data[45];
            out->lightbar.g = data[46];
            out->lightbar.b = data[47];
            out->lightbar.valid = true;
        }
        return NimbusControllerError::None;
    }
}

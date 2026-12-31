#pragma once

#include "../../common/NimbusControllerError.h"
#include "../../common/NimbusControllerState.h"
#include "DualSenseIds.h"

#include <cstddef>
#include <cstdint>

namespace nimbus::controller
{
    struct ParseResult
    {
        NimbusControllerError error = NimbusControllerError::None;
        NimbusControllerState state;
        DualSenseTransport transport = DualSenseTransport::Unknown;
    };

    uint32_t Crc32Ieee(const uint8_t* data, size_t length, uint32_t crc) noexcept;
    bool CheckDualSenseBtCrc(const uint8_t* data, size_t size) noexcept;
    uint32_t DualSenseBtCrc(const uint8_t* data, size_t sizeWithoutCrc, uint8_t seed) noexcept;
    void WriteDualSenseBtEnableReport(uint8_t out[kBtOutputReportSize]) noexcept;

    ParseResult ParseDualSenseInputReport(
        const uint8_t* data,
        size_t size,
        uint32_t deviceId,
        uint64_t captureTimestampUs) noexcept;
}

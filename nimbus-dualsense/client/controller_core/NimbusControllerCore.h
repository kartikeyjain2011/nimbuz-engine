#pragma once

#include "../../common/NimbusControllerError.h"
#include "../../common/NimbusControllerState.h"
#include "../../protocol/NimbusControllerProtocol.h"
#include "../hid_parser/DualSenseParser.h"

#include <cstdint>

namespace nimbus::controller
{
    class NimbusControllerCore
    {
    public:
        explicit NimbusControllerCore(uint32_t deviceId) noexcept;

        ParseResult IngestRawReport(
            const uint8_t* data,
            size_t size,
            uint64_t captureTimestampUs) noexcept;

        ControllerInputPacket EncodeCurrent(uint64_t encodeTimestampUs) noexcept;

        const NimbusControllerState& State() const noexcept { return m_state; }
        uint32_t NextSequence() noexcept;
        void Neutralize() noexcept;
        bool HasState() const noexcept { return m_hasState; }

    private:
        uint32_t m_deviceId = 0;
        uint32_t m_nextSequence = 1;
        bool m_hasState = false;
        NimbusControllerState m_state;
    };

    uint64_t MonotonicMicros() noexcept;
}

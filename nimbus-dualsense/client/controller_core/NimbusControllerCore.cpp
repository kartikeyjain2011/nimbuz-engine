#include "NimbusControllerCore.h"

#include <chrono>

namespace nimbus::controller
{
    uint64_t MonotonicMicros() noexcept
    {
        using Clock = std::chrono::steady_clock;
        return static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                Clock::now().time_since_epoch())
                .count());
    }

    NimbusControllerCore::NimbusControllerCore(uint32_t deviceId) noexcept
        : m_deviceId(deviceId)
    {
        Neutralize();
        m_state.deviceId = deviceId;
    }

    ParseResult NimbusControllerCore::IngestRawReport(
        const uint8_t* data,
        size_t size,
        uint64_t captureTimestampUs) noexcept
    {
        ParseResult parsed = ParseDualSenseInputReport(
            data, size, m_deviceId, captureTimestampUs);
        if (parsed.error != NimbusControllerError::None)
        {
            if (m_hasState)
                Neutralize();
            return parsed;
        }
        m_state = parsed.state;
        m_state.deviceId = m_deviceId;
        m_state.t2NormalizedUs = MonotonicMicros();
        m_hasState = true;
        parsed.state = m_state;
        return parsed;
    }

    ControllerInputPacket NimbusControllerCore::EncodeCurrent(
        uint64_t encodeTimestampUs) noexcept
    {
        const uint32_t sequence = NextSequence();
        m_state.sequence = sequence;
        m_state.t3EncodedUs = encodeTimestampUs;
        return EncodeInputPacket(m_state, sequence, encodeTimestampUs);
    }

    uint32_t NimbusControllerCore::NextSequence() noexcept
    {
        const uint32_t sequence = m_nextSequence;
        if (m_nextSequence != 0xFFFFFFFFu)
            ++m_nextSequence;
        return sequence;
    }

    void NimbusControllerCore::Neutralize() noexcept
    {
        nimbus::controller::Neutralize(m_state);
        m_state.deviceId = m_deviceId;
        m_hasState = false;
    }
}

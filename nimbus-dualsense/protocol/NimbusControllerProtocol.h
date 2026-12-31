#pragma once

#include "../common/NimbusControllerError.h"
#include "../common/NimbusControllerState.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace nimbus::controller
{
    inline constexpr uint8_t kProtocolVersion = 1;
    inline constexpr uint8_t kMagic0 = 0x43;
    inline constexpr uint8_t kMagic1 = 0x4E;
    inline constexpr uint8_t kPacketInput = 1;
    inline constexpr uint8_t kPacketOutput = 2;
    inline constexpr uint8_t kPacketDisconnect = 3;
    inline constexpr uint8_t kPacketKeepalive = 4;
    inline constexpr size_t kHeaderSize = 22;
    inline constexpr size_t kInputPayloadSize = 48;
    inline constexpr size_t kInputPacketSize = kHeaderSize + kInputPayloadSize;
    inline constexpr uint32_t kButtonCross = 1u << 0;
    inline constexpr uint32_t kButtonCircle = 1u << 1;
    inline constexpr uint32_t kButtonSquare = 1u << 2;
    inline constexpr uint32_t kButtonTriangle = 1u << 3;
    inline constexpr uint32_t kButtonL1 = 1u << 4;
    inline constexpr uint32_t kButtonR1 = 1u << 5;
    inline constexpr uint32_t kButtonL3 = 1u << 6;
    inline constexpr uint32_t kButtonR3 = 1u << 7;
    inline constexpr uint32_t kButtonCreate = 1u << 8;
    inline constexpr uint32_t kButtonOptions = 1u << 9;
    inline constexpr uint32_t kButtonPs = 1u << 10;
    inline constexpr uint32_t kButtonTouchpad = 1u << 11;
    inline constexpr uint32_t kButtonMute = 1u << 12;
    inline constexpr uint32_t kButtonUp = 1u << 13;
    inline constexpr uint32_t kButtonDown = 1u << 14;
    inline constexpr uint32_t kButtonLeft = 1u << 15;
    inline constexpr uint32_t kButtonRight = 1u << 16;

    using ControllerInputPacket = std::array<uint8_t, kInputPacketSize>;

    uint32_t PackButtons(const NimbusControllerState& state) noexcept;
    void UnpackButtons(uint32_t bits, NimbusControllerState& state) noexcept;

    ControllerInputPacket EncodeInputPacket(
        const NimbusControllerState& state,
        uint32_t sequence,
        uint64_t timestampUs) noexcept;

    NimbusControllerError DecodeInputPacket(
        const uint8_t* data,
        size_t size,
        NimbusControllerState* out) noexcept;

    class ProtocolReceiver
    {
    public:
        static constexpr uint32_t kStaleTimestampUs = 250000;

        NimbusControllerError Accept(
            const uint8_t* data,
            size_t size,
            NimbusControllerState* out) noexcept;

        void Reset() noexcept;
        uint32_t LastSequence() const noexcept { return m_lastSequence; }
        uint32_t GapCount() const noexcept { return m_gaps; }

    private:
        uint32_t m_lastSequence = 0;
        uint64_t m_lastTimestampUs = 0;
        uint32_t m_gaps = 0;
        bool m_havePacket = false;
    };
}

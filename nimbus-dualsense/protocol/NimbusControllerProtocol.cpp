#include "NimbusControllerProtocol.h"

#include <cstring>

namespace nimbus::controller
{
    namespace
    {
        void WriteU16LE(uint8_t* data, uint16_t value) noexcept
        {
            data[0] = static_cast<uint8_t>(value & 0xffu);
            data[1] = static_cast<uint8_t>((value >> 8) & 0xffu);
        }

        void WriteU32LE(uint8_t* data, uint32_t value) noexcept
        {
            data[0] = static_cast<uint8_t>(value & 0xffu);
            data[1] = static_cast<uint8_t>((value >> 8) & 0xffu);
            data[2] = static_cast<uint8_t>((value >> 16) & 0xffu);
            data[3] = static_cast<uint8_t>((value >> 24) & 0xffu);
        }

        void WriteU64LE(uint8_t* data, uint64_t value) noexcept
        {
            WriteU32LE(data, static_cast<uint32_t>(value));
            WriteU32LE(data + 4, static_cast<uint32_t>(value >> 32));
        }

        uint16_t ReadU16LE(const uint8_t* data) noexcept
        {
            return static_cast<uint16_t>(data[0]) |
                   static_cast<uint16_t>(static_cast<uint16_t>(data[1]) << 8);
        }

        uint32_t ReadU32LE(const uint8_t* data) noexcept
        {
            return static_cast<uint32_t>(data[0]) |
                   (static_cast<uint32_t>(data[1]) << 8) |
                   (static_cast<uint32_t>(data[2]) << 16) |
                   (static_cast<uint32_t>(data[3]) << 24);
        }

        uint64_t ReadU64LE(const uint8_t* data) noexcept
        {
            return static_cast<uint64_t>(ReadU32LE(data)) |
                   (static_cast<uint64_t>(ReadU32LE(data + 4)) << 32);
        }

        void WriteTouch(uint8_t* data, const TouchState& touch) noexcept
        {
            data[0] = touch.active ? 1 : 0;
            data[1] = touch.id;
            WriteU16LE(data + 2, touch.x);
            WriteU16LE(data + 4, touch.y);
            data[6] = 0;
            data[7] = 0;
        }

        void ReadTouch(const uint8_t* data, TouchState& touch) noexcept
        {
            touch.active = data[0] != 0;
            touch.id = data[1];
            touch.x = ReadU16LE(data + 2);
            touch.y = ReadU16LE(data + 4);
        }
    }

    uint32_t PackButtons(const NimbusControllerState& state) noexcept
    {
        uint32_t bits = 0;
        if (state.cross) bits |= kButtonCross;
        if (state.circle) bits |= kButtonCircle;
        if (state.square) bits |= kButtonSquare;
        if (state.triangle) bits |= kButtonTriangle;
        if (state.l1) bits |= kButtonL1;
        if (state.r1) bits |= kButtonR1;
        if (state.l3) bits |= kButtonL3;
        if (state.r3) bits |= kButtonR3;
        if (state.create) bits |= kButtonCreate;
        if (state.options) bits |= kButtonOptions;
        if (state.ps) bits |= kButtonPs;
        if (state.touchpad) bits |= kButtonTouchpad;
        if (state.mute) bits |= kButtonMute;
        if (state.dpadUp) bits |= kButtonUp;
        if (state.dpadDown) bits |= kButtonDown;
        if (state.dpadLeft) bits |= kButtonLeft;
        if (state.dpadRight) bits |= kButtonRight;
        return bits;
    }

    void UnpackButtons(uint32_t bits, NimbusControllerState& state) noexcept
    {
        state.cross = (bits & kButtonCross) != 0;
        state.circle = (bits & kButtonCircle) != 0;
        state.square = (bits & kButtonSquare) != 0;
        state.triangle = (bits & kButtonTriangle) != 0;
        state.l1 = (bits & kButtonL1) != 0;
        state.r1 = (bits & kButtonR1) != 0;
        state.l3 = (bits & kButtonL3) != 0;
        state.r3 = (bits & kButtonR3) != 0;
        state.create = (bits & kButtonCreate) != 0;
        state.options = (bits & kButtonOptions) != 0;
        state.ps = (bits & kButtonPs) != 0;
        state.touchpad = (bits & kButtonTouchpad) != 0;
        state.mute = (bits & kButtonMute) != 0;
        state.dpadUp = (bits & kButtonUp) != 0;
        state.dpadDown = (bits & kButtonDown) != 0;
        state.dpadLeft = (bits & kButtonLeft) != 0;
        state.dpadRight = (bits & kButtonRight) != 0;
    }

    ControllerInputPacket EncodeInputPacket(
        const NimbusControllerState& state,
        uint32_t sequence,
        uint64_t timestampUs) noexcept
    {
        ControllerInputPacket packet{};
        packet[0] = kMagic0;
        packet[1] = kMagic1;
        packet[2] = kProtocolVersion;
        packet[3] = kPacketInput;
        WriteU32LE(&packet[4], state.deviceId);
        WriteU32LE(&packet[8], sequence);
        WriteU64LE(&packet[12], timestampUs);
        WriteU16LE(&packet[20], static_cast<uint16_t>(kInputPayloadSize));

        uint8_t* payload = &packet[kHeaderSize];
        WriteU32LE(payload, PackButtons(state));
        payload[4] = state.leftStickX;
        payload[5] = state.leftStickY;
        payload[6] = state.rightStickX;
        payload[7] = state.rightStickY;
        payload[8] = state.l2;
        payload[9] = state.r2;
        payload[10] = state.connected ? 1 : 0;
        payload[11] = state.battery.percent;
        payload[12] = static_cast<uint8_t>(state.battery.charge);
        payload[13] = 0;
        WriteTouch(payload + 14, state.touch1);
        WriteTouch(payload + 22, state.touch2);
        WriteU16LE(payload + 30, static_cast<uint16_t>(state.imu.gyroX));
        WriteU16LE(payload + 32, static_cast<uint16_t>(state.imu.gyroY));
        WriteU16LE(payload + 34, static_cast<uint16_t>(state.imu.gyroZ));
        WriteU16LE(payload + 36, static_cast<uint16_t>(state.imu.accelX));
        WriteU16LE(payload + 38, static_cast<uint16_t>(state.imu.accelY));
        WriteU16LE(payload + 40, static_cast<uint16_t>(state.imu.accelZ));
        return packet;
    }

    NimbusControllerError DecodeInputPacket(
        const uint8_t* data,
        size_t size,
        NimbusControllerState* out) noexcept
    {
        if (!out)
            return NimbusControllerError::MalformedPacket;
        if (!data || size != kInputPacketSize ||
            data[0] != kMagic0 || data[1] != kMagic1 ||
            data[2] != kProtocolVersion || data[3] != kPacketInput)
        {
            return NimbusControllerError::MalformedPacket;
        }
        if (ReadU16LE(data + 20) != kInputPayloadSize)
            return NimbusControllerError::MalformedPacket;

        const uint32_t sequence = ReadU32LE(data + 8);
        if (sequence == 0)
            return NimbusControllerError::MalformedPacket;

        const uint8_t* payload = data + kHeaderSize;
        *out = NimbusControllerState{};
        out->deviceId = ReadU32LE(data + 4);
        out->sequence = sequence;
        out->timestampUs = ReadU64LE(data + 12);
        UnpackButtons(ReadU32LE(payload), *out);
        out->leftStickX = payload[4];
        out->leftStickY = payload[5];
        out->rightStickX = payload[6];
        out->rightStickY = payload[7];
        out->l2 = payload[8];
        out->r2 = payload[9];
        out->connected = payload[10] != 0;
        out->battery.percent = payload[11];
        out->battery.charge = static_cast<BatteryCharge>(payload[12]);
        ReadTouch(payload + 14, out->touch1);
        ReadTouch(payload + 22, out->touch2);
        out->imu.gyroX = static_cast<int16_t>(ReadU16LE(payload + 30));
        out->imu.gyroY = static_cast<int16_t>(ReadU16LE(payload + 32));
        out->imu.gyroZ = static_cast<int16_t>(ReadU16LE(payload + 34));
        out->imu.accelX = static_cast<int16_t>(ReadU16LE(payload + 36));
        out->imu.accelY = static_cast<int16_t>(ReadU16LE(payload + 38));
        out->imu.accelZ = static_cast<int16_t>(ReadU16LE(payload + 40));
        return NimbusControllerError::None;
    }

    NimbusControllerError ProtocolReceiver::Accept(
        const uint8_t* data,
        size_t size,
        NimbusControllerState* out) noexcept
    {
        NimbusControllerState decoded;
        const NimbusControllerError decode = DecodeInputPacket(data, size, &decoded);
        if (decode != NimbusControllerError::None)
            return decode;

        if (m_havePacket)
        {
            if (decoded.sequence == m_lastSequence)
                return NimbusControllerError::DuplicatePacket;
            if (decoded.sequence < m_lastSequence)
                return NimbusControllerError::StalePacket;
            if (m_lastTimestampUs > decoded.timestampUs &&
                (m_lastTimestampUs - decoded.timestampUs) > kStaleTimestampUs)
            {
                return NimbusControllerError::StalePacket;
            }
            if (decoded.sequence > m_lastSequence + 1u)
                ++m_gaps;
        }

        m_havePacket = true;
        m_lastSequence = decoded.sequence;
        m_lastTimestampUs = decoded.timestampUs;
        if (out)
            *out = decoded;
        return NimbusControllerError::None;
    }

    void ProtocolReceiver::Reset() noexcept
    {
        m_lastSequence = 0;
        m_lastTimestampUs = 0;
        m_gaps = 0;
        m_havePacket = false;
    }
}

#include "DualSenseParser.h"

#include <cstring>

namespace nimbus::controller
{
    namespace
    {
        constexpr uint8_t kBtn0Square   = 1u << 4;
        constexpr uint8_t kBtn0Cross    = 1u << 5;
        constexpr uint8_t kBtn0Circle   = 1u << 6;
        constexpr uint8_t kBtn0Triangle = 1u << 7;
        constexpr uint8_t kBtn1L1       = 1u << 0;
        constexpr uint8_t kBtn1R1       = 1u << 1;
        constexpr uint8_t kBtn1L2       = 1u << 2;
        constexpr uint8_t kBtn1R2       = 1u << 3;
        constexpr uint8_t kBtn1Create   = 1u << 4;
        constexpr uint8_t kBtn1Options  = 1u << 5;
        constexpr uint8_t kBtn1L3       = 1u << 6;
        constexpr uint8_t kBtn1R3       = 1u << 7;
        constexpr uint8_t kBtn2Ps       = 1u << 0;
        constexpr uint8_t kBtn2Touch    = 1u << 1;
        constexpr uint8_t kBtn2Mute     = 1u << 2;
        constexpr uint8_t kTouchInactive = 1u << 7;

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

        void DecodeHat(uint8_t hat, NimbusControllerState& state) noexcept
        {
            state.dpadUp = state.dpadDown = state.dpadLeft = state.dpadRight = false;
            switch (hat & 0x0Fu)
            {
            case 0: state.dpadUp = true; break;
            case 1: state.dpadUp = state.dpadRight = true; break;
            case 2: state.dpadRight = true; break;
            case 3: state.dpadDown = state.dpadRight = true; break;
            case 4: state.dpadDown = true; break;
            case 5: state.dpadDown = state.dpadLeft = true; break;
            case 6: state.dpadLeft = true; break;
            case 7: state.dpadUp = state.dpadLeft = true; break;
            default: break;
            }
        }

        void DecodeTouch(const uint8_t* point, TouchState& touch) noexcept
        {
            touch.id = static_cast<uint8_t>(point[0] & 0x7Fu);
            touch.active = (point[0] & kTouchInactive) == 0;
            const uint8_t xHi = static_cast<uint8_t>(point[2] & 0x0Fu);
            const uint8_t yLo = static_cast<uint8_t>((point[2] >> 4) & 0x0Fu);
            touch.x = static_cast<uint16_t>(
                (static_cast<uint16_t>(xHi) << 8) | point[1]);
            touch.y = static_cast<uint16_t>(
                (static_cast<uint16_t>(point[3]) << 4) | yLo);
            if (!touch.active)
            {
                touch.x = 0;
                touch.y = 0;
            }
        }

        void DecodeBattery(uint8_t status0, BatteryState& battery) noexcept
        {
            const uint8_t capacity = static_cast<uint8_t>(status0 & 0x0Fu);
            const uint8_t charging = static_cast<uint8_t>((status0 >> 4) & 0x0Fu);
            switch (charging)
            {
            case 0:
                battery.charge = BatteryCharge::Discharging;
                battery.percent = static_cast<uint8_t>(capacity * 10u + 5u);
                if (battery.percent > 100)
                    battery.percent = 100;
                break;
            case 1:
                battery.charge = BatteryCharge::Charging;
                battery.percent = static_cast<uint8_t>(capacity * 10u + 5u);
                if (battery.percent > 100)
                    battery.percent = 100;
                break;
            case 2:
                battery.charge = BatteryCharge::Full;
                battery.percent = 100;
                break;
            default:
                battery.charge = BatteryCharge::Unknown;
                battery.percent = static_cast<uint8_t>(capacity * 10u);
                break;
            }
        }

        ParseResult Fail(NimbusControllerError error) noexcept
        {
            ParseResult result;
            result.error = error;
            return result;
        }

        void DecodeCommonBody(
            const uint8_t* body,
            NimbusControllerState& state) noexcept
        {
            state.leftStickX = body[0];
            state.leftStickY = body[1];
            state.rightStickX = body[2];
            state.rightStickY = body[3];
            state.l2 = body[4];
            state.r2 = body[5];
            DecodeHat(body[7], state);
            state.square   = (body[7] & kBtn0Square) != 0;
            state.cross    = (body[7] & kBtn0Cross) != 0;
            state.circle   = (body[7] & kBtn0Circle) != 0;
            state.triangle = (body[7] & kBtn0Triangle) != 0;
            state.l1      = (body[8] & kBtn1L1) != 0;
            state.r1      = (body[8] & kBtn1R1) != 0;
            state.create  = (body[8] & kBtn1Create) != 0;
            state.options = (body[8] & kBtn1Options) != 0;
            state.l3      = (body[8] & kBtn1L3) != 0;
            state.r3      = (body[8] & kBtn1R3) != 0;
            state.ps       = (body[9] & kBtn2Ps) != 0;
            state.touchpad = (body[9] & kBtn2Touch) != 0;
            state.mute     = (body[9] & kBtn2Mute) != 0;
            state.imu.gyroX = static_cast<int16_t>(ReadU16LE(body + 15));
            state.imu.gyroY = static_cast<int16_t>(ReadU16LE(body + 17));
            state.imu.gyroZ = static_cast<int16_t>(ReadU16LE(body + 19));
            state.imu.accelX = static_cast<int16_t>(ReadU16LE(body + 21));
            state.imu.accelY = static_cast<int16_t>(ReadU16LE(body + 23));
            state.imu.accelZ = static_cast<int16_t>(ReadU16LE(body + 25));
            state.imu.sensorTimestampRaw = ReadU32LE(body + 27);
            DecodeTouch(body + 32, state.touch1);
            DecodeTouch(body + 36, state.touch2);
            DecodeBattery(body[52], state.battery);
        }
    }

    uint32_t Crc32Ieee(const uint8_t* data, size_t length, uint32_t crc) noexcept
    {
        for (size_t i = 0; i < length; ++i)
        {
            crc ^= data[i];
            for (int bit = 0; bit < 8; ++bit)
            {
                const uint32_t mask = 0u - (crc & 1u);
                crc = (crc >> 1) ^ (0xEDB88320u & mask);
            }
        }
        return crc;
    }

    uint32_t DualSenseBtCrc(const uint8_t* data, size_t sizeWithoutCrc, uint8_t seed) noexcept
    {
        uint32_t crc = Crc32Ieee(&seed, 1, 0xFFFFFFFFu);
        crc = Crc32Ieee(data, sizeWithoutCrc, crc);
        return ~crc;
    }

    bool CheckDualSenseBtCrc(const uint8_t* data, size_t size) noexcept
    {
        if (!data || size < 5)
            return false;
        return DualSenseBtCrc(data, size - 4, kBtInputCrcSeed) == ReadU32LE(data + size - 4);
    }

    void WriteDualSenseBtEnableReport(uint8_t out[kBtOutputReportSize]) noexcept
    {
        // Kick the Bluetooth HID stream. Lightbar-valid only; RGB stays 0.
        // BT payload after [id][tag] matches USB output bytes after report ID.
        std::memset(out, 0, kBtOutputReportSize);
        out[0] = kBtOutputReportId;
        out[1] = 0x02;
        out[3] = 0x04;
        const uint32_t crc = DualSenseBtCrc(out, kBtOutputReportSize - 4, kBtOutputCrcSeed);
        out[kBtOutputReportSize - 4] = static_cast<uint8_t>(crc);
        out[kBtOutputReportSize - 3] = static_cast<uint8_t>(crc >> 8);
        out[kBtOutputReportSize - 2] = static_cast<uint8_t>(crc >> 16);
        out[kBtOutputReportSize - 1] = static_cast<uint8_t>(crc >> 24);
    }

    ParseResult ParseDualSenseInputReport(
        const uint8_t* data,
        size_t size,
        uint32_t deviceId,
        uint64_t captureTimestampUs) noexcept
    {
        if (!data || size == 0)
            return Fail(NimbusControllerError::InvalidReport);

        ParseResult result;
        result.state.deviceId = deviceId;
        result.state.t1CaptureUs = captureTimestampUs;
        result.state.timestampUs = captureTimestampUs;
        result.state.connected = true;

        if (size == kUsbInputReportSize && data[0] == kUsbInputReportId)
        {
            result.transport = DualSenseTransport::Usb;
            DecodeCommonBody(data + 1, result.state);
            result.state.t2NormalizedUs = captureTimestampUs;
            return result;
        }

        if (size == kBtInputReportSize && data[0] == kBtInputReportId)
        {
            if (!CheckDualSenseBtCrc(data, size))
                return Fail(NimbusControllerError::InvalidReport);
            result.transport = DualSenseTransport::Bluetooth;
            DecodeCommonBody(data + 2, result.state);
            result.state.t2NormalizedUs = captureTimestampUs;
            return result;
        }

        if (data[0] == kUsbInputReportId || data[0] == kBtInputReportId)
            return Fail(NimbusControllerError::UnsupportedReport);
        return Fail(NimbusControllerError::InvalidReport);
    }
}

#include "../client/hid_parser/DualSenseOutputParser.h"
#include "../client/hid_parser/DualSenseParser.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>

using namespace nimbus::controller;

namespace
{
    bool Check(bool condition, const char* expression, int line)
    {
        if (!condition)
        {
            std::cerr << "CHECK failed at line " << line << ": " << expression << "\n";
            return false;
        }
        return true;
    }

#define CHECK(expression) \
    do { if (!Check((expression), #expression, __LINE__)) return false; } while (false)

    using UsbReport = std::array<uint8_t, kUsbInputReportSize>;
    using BtReport = std::array<uint8_t, kBtInputReportSize>;

    UsbReport NeutralUsb()
    {
        UsbReport report{};
        report[0] = kUsbInputReportId;
        report[1] = report[2] = report[3] = report[4] = 0x80;
        report[8] = 0x08;
        // Touch contact bit 7 = inactive. A zeroed slot is an active finger.
        report[33] = 0x80;
        report[37] = 0x80;
        return report;
    }

    void WriteU32LE(uint8_t* data, uint32_t value)
    {
        data[0] = static_cast<uint8_t>(value & 0xffu);
        data[1] = static_cast<uint8_t>((value >> 8) & 0xffu);
        data[2] = static_cast<uint8_t>((value >> 16) & 0xffu);
        data[3] = static_cast<uint8_t>((value >> 24) & 0xffu);
    }

    BtReport UsbToBt(const UsbReport& usb)
    {
        BtReport bt{};
        bt[0] = kBtInputReportId;
        std::memcpy(&bt[2], &usb[1], 63);
        const uint8_t seed = kBtInputCrcSeed;
        uint32_t crc = Crc32Ieee(&seed, 1, 0xFFFFFFFFu);
        crc = Crc32Ieee(bt.data(), kBtInputReportSize - 4, crc);
        crc = ~crc;
        WriteU32LE(&bt[kBtInputReportSize - 4], crc);
        return bt;
    }

    bool TestButtons()
    {
        struct Case
        {
            const char* name;
            size_t offset;
            uint8_t mask;
            bool NimbusControllerState::* field;
        };
        const Case cases[] = {
            {"square", 8, 1u << 4, &NimbusControllerState::square},
            {"cross", 8, 1u << 5, &NimbusControllerState::cross},
            {"circle", 8, 1u << 6, &NimbusControllerState::circle},
            {"triangle", 8, 1u << 7, &NimbusControllerState::triangle},
            {"l1", 9, 1u << 0, &NimbusControllerState::l1},
            {"r1", 9, 1u << 1, &NimbusControllerState::r1},
            {"create", 9, 1u << 4, &NimbusControllerState::create},
            {"options", 9, 1u << 5, &NimbusControllerState::options},
            {"l3", 9, 1u << 6, &NimbusControllerState::l3},
            {"r3", 9, 1u << 7, &NimbusControllerState::r3},
            {"ps", 10, 1u << 0, &NimbusControllerState::ps},
            {"touchpad", 10, 1u << 1, &NimbusControllerState::touchpad},
            {"mute", 10, 1u << 2, &NimbusControllerState::mute},
        };

        for (const Case& test : cases)
        {
            UsbReport pressed = NeutralUsb();
            pressed[test.offset] = static_cast<uint8_t>(
                (pressed[test.offset] & 0x0Fu) | test.mask);
            const ParseResult on = ParseDualSenseInputReport(
                pressed.data(), pressed.size(), 1, 10);
            CHECK(on.error == NimbusControllerError::None);
            CHECK(on.state.*test.field);
            CHECK(on.state.connected);

            const ParseResult off = ParseDualSenseInputReport(
                NeutralUsb().data(), kUsbInputReportSize, 1, 11);
            CHECK(off.error == NimbusControllerError::None);
            CHECK(!(off.state.*test.field));
        }
        return true;
    }

    bool TestHatAndAnalogs()
    {
        UsbReport north = NeutralUsb();
        north[8] = 0x00;
        ParseResult parsed = ParseDualSenseInputReport(
            north.data(), north.size(), 1, 1);
        CHECK(parsed.state.dpadUp && !parsed.state.dpadDown);

        UsbReport se = NeutralUsb();
        se[8] = 0x03;
        parsed = ParseDualSenseInputReport(se.data(), se.size(), 1, 2);
        CHECK(parsed.state.dpadDown && parsed.state.dpadRight);

        UsbReport analog = NeutralUsb();
        analog[1] = 0x00;
        analog[2] = 0xFF;
        analog[3] = 0x40;
        analog[4] = 0xC0;
        analog[5] = 0x10;
        analog[6] = 0xF0;
        parsed = ParseDualSenseInputReport(analog.data(), analog.size(), 1, 3);
        CHECK(parsed.state.leftStickX == 0x00);
        CHECK(parsed.state.leftStickY == 0xFF);
        CHECK(parsed.state.rightStickX == 0x40);
        CHECK(parsed.state.rightStickY == 0xC0);
        CHECK(parsed.state.l2 == 0x10);
        CHECK(parsed.state.r2 == 0xF0);
        CHECK(parsed.transport == DualSenseTransport::Usb);

        // Digital L2/R2 bits must not collapse analog triggers to booleans.
        analog[9] = static_cast<uint8_t>((1u << 2) | (1u << 3));
        parsed = ParseDualSenseInputReport(analog.data(), analog.size(), 1, 4);
        CHECK(parsed.error == NimbusControllerError::None);
        CHECK(parsed.state.l2 == 0x10);
        CHECK(parsed.state.r2 == 0xF0);
        return true;
    }

    bool TestTouchImuBattery()
    {
        UsbReport report = NeutralUsb();
        report[16] = 0x02;
        report[17] = 0x00; // gyroX = 2
        report[33] = 0x03; // touch0 active, id 3
        report[34] = 0x10;
        report[35] = 0x20; // x_hi=0x0, y_lo=0x2 → wait packed x_hi:4 y_lo:4
        report[36] = 0x01; // y_hi
        // x = (0<<8)|0x10 = 16, y = (1<<4)|2 = 18 if byte35 = 0x20
        report[53] = 0x14; // charging=1, capacity=4 → 45%
        const ParseResult parsed = ParseDualSenseInputReport(
            report.data(), report.size(), 7, 99);
        CHECK(parsed.error == NimbusControllerError::None);
        CHECK(parsed.state.imu.gyroX == 2);
        CHECK(parsed.state.touch1.active);
        CHECK(parsed.state.touch1.id == 3);
        CHECK(parsed.state.touch1.x == 16);
        CHECK(parsed.state.touch1.y == 18);
        CHECK(!parsed.state.touch2.active);
        CHECK(parsed.state.battery.charge == BatteryCharge::Charging);
        CHECK(parsed.state.battery.percent == 45);
        return true;
    }

    bool TestBluetoothCrcAndRejects()
    {
        const UsbReport usb = NeutralUsb();
        const BtReport bt = UsbToBt(usb);
        ParseResult parsed = ParseDualSenseInputReport(
            bt.data(), bt.size(), 1, 1);
        CHECK(parsed.error == NimbusControllerError::None);
        CHECK(parsed.transport == DualSenseTransport::Bluetooth);
        CHECK(parsed.state.leftStickX == 0x80);

        BtReport bad = bt;
        bad[74] ^= 0xFF;
        parsed = ParseDualSenseInputReport(bad.data(), bad.size(), 1, 2);
        CHECK(parsed.error == NimbusControllerError::InvalidReport);

        uint8_t shortReport[4] = {0x01, 0x80, 0x80, 0x80};
        parsed = ParseDualSenseInputReport(shortReport, sizeof(shortReport), 1, 3);
        CHECK(parsed.error == NimbusControllerError::UnsupportedReport);

        uint8_t unknown[kUsbInputReportSize]{};
        unknown[0] = 0x99;
        parsed = ParseDualSenseInputReport(unknown, sizeof(unknown), 1, 4);
        CHECK(parsed.error == NimbusControllerError::InvalidReport);

        parsed = ParseDualSenseInputReport(nullptr, 0, 1, 5);
        CHECK(parsed.error == NimbusControllerError::InvalidReport);

        uint8_t enable[kBtOutputReportSize]{};
        WriteDualSenseBtEnableReport(enable);
        CHECK(enable[0] == kBtOutputReportId);
        CHECK(DualSenseBtCrc(enable, kBtOutputReportSize - 4, kBtOutputCrcSeed) ==
              static_cast<uint32_t>(
                  enable[74] | (enable[75] << 8) | (enable[76] << 16) | (enable[77] << 24)));
        return true;
    }

    bool TestOutputRumble()
    {
        uint8_t output[kUsbOutputReportSize]{};
        output[0] = kUsbOutputReportId;
        output[1] = 0x01;
        output[2] = 0x04;
        output[3] = 0x11;
        output[4] = 0x22;
        output[45] = 10;
        output[46] = 20;
        output[47] = 30;
        NimbusOutputCommand command;
        CHECK(ParseDualSenseUsbOutputReport(
            output, sizeof(output), &command) == NimbusControllerError::None);
        CHECK(command.haptics.valid);
        CHECK(command.haptics.rightMotor == 0x11);
        CHECK(command.haptics.leftMotor == 0x22);
        CHECK(command.lightbar.valid);
        CHECK(command.lightbar.r == 10);
        CHECK(command.lightbar.g == 20);
        CHECK(command.lightbar.b == 30);
        CHECK(ParseDualSenseUsbOutputReport(
            output, 8, &command) == NimbusControllerError::InvalidReport);
        return true;
    }
}

int main()
{
    const bool passed =
        TestButtons() &&
        TestHatAndAnalogs() &&
        TestTouchImuBattery() &&
        TestBluetoothCrcAndRejects() &&
        TestOutputRumble();
    if (passed)
        std::cout << "dualsense parser tests passed\n";
    return passed ? 0 : 1;
}

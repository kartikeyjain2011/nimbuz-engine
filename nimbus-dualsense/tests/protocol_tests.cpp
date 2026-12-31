#include "../client/controller_core/NimbusControllerCore.h"
#include "../protocol/NimbusControllerProtocol.h"

#include <array>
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

    NimbusControllerState Sample()
    {
        NimbusControllerState state;
        state.deviceId = 4;
        state.connected = true;
        state.cross = true;
        state.l1 = true;
        state.dpadUp = true;
        state.leftStickX = 10;
        state.leftStickY = 20;
        state.rightStickX = 30;
        state.rightStickY = 40;
        state.l2 = 50;
        state.r2 = 60;
        state.touch1.active = true;
        state.touch1.id = 2;
        state.touch1.x = 100;
        state.touch1.y = 200;
        state.imu.gyroX = -3;
        state.battery.percent = 75;
        state.battery.charge = BatteryCharge::Discharging;
        return state;
    }

    bool TestRoundTrip()
    {
        const NimbusControllerState state = Sample();
        const ControllerInputPacket packet = EncodeInputPacket(state, 9, 12345);
        NimbusControllerState decoded;
        CHECK(DecodeInputPacket(packet.data(), packet.size(), &decoded) ==
              NimbusControllerError::None);
        CHECK(decoded.deviceId == 4);
        CHECK(decoded.sequence == 9);
        CHECK(decoded.timestampUs == 12345);
        CHECK(decoded.cross && decoded.l1 && decoded.dpadUp);
        CHECK(!decoded.circle);
        CHECK(decoded.leftStickX == 10 && decoded.r2 == 60);
        CHECK(decoded.touch1.active && decoded.touch1.x == 100);
        CHECK(decoded.imu.gyroX == -3);
        CHECK(decoded.battery.percent == 75);
        return true;
    }

    bool TestReceiverRules()
    {
        ProtocolReceiver receiver;
        const NimbusControllerState state = Sample();
        const auto first = EncodeInputPacket(state, 1, 400000);
        NimbusControllerState out;
        CHECK(receiver.Accept(first.data(), first.size(), &out) ==
              NimbusControllerError::None);
        CHECK(receiver.Accept(first.data(), first.size(), &out) ==
              NimbusControllerError::DuplicatePacket);

        const auto gap = EncodeInputPacket(state, 4, 500000);
        CHECK(receiver.Accept(gap.data(), gap.size(), &out) ==
              NimbusControllerError::None);
        CHECK(receiver.GapCount() == 1);

        const auto staleSeq = EncodeInputPacket(state, 2, 600000);
        CHECK(receiver.Accept(staleSeq.data(), staleSeq.size(), &out) ==
              NimbusControllerError::StalePacket);

        const auto jitter = EncodeInputPacket(state, 5, 499000);
        CHECK(receiver.Accept(jitter.data(), jitter.size(), &out) ==
              NimbusControllerError::None);

        const auto staleTime = EncodeInputPacket(state, 6, 100000);
        CHECK(receiver.Accept(staleTime.data(), staleTime.size(), &out) ==
              NimbusControllerError::StalePacket);

        uint8_t bad[kInputPacketSize]{};
        CHECK(receiver.Accept(bad, sizeof(bad), &out) ==
              NimbusControllerError::MalformedPacket);
        CHECK(receiver.Accept(first.data(), 8, &out) ==
              NimbusControllerError::MalformedPacket);
        return true;
    }

    bool TestCore()
    {
        std::array<uint8_t, kUsbInputReportSize> report{};
        report[0] = kUsbInputReportId;
        report[1] = report[2] = report[3] = report[4] = 0x80;
        report[8] = static_cast<uint8_t>(0x08 | (1u << 5));
        NimbusControllerCore core(3);
        const ParseResult parsed = core.IngestRawReport(report.data(), report.size(), 50);
        CHECK(parsed.error == NimbusControllerError::None);
        CHECK(core.State().cross);
        CHECK(core.HasState());
        const auto packet = core.EncodeCurrent(80);
        CHECK(packet[8] == 1);
        uint8_t bad[4]{0x01, 0, 0, 0};
        CHECK(core.IngestRawReport(bad, sizeof(bad), 90).error !=
              NimbusControllerError::None);
        CHECK(!core.HasState());
        CHECK(!core.State().cross);
        CHECK(core.State().leftStickX == 0x80);
        return true;
    }
}

int main()
{
    const bool passed = TestRoundTrip() && TestReceiverRules() && TestCore();
    if (passed)
        std::cout << "controller protocol tests passed\n";
    return passed ? 0 : 1;
}

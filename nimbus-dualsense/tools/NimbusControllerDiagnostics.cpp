#include "../client/controller_core/NimbusControllerCore.h"
#include "../client/dualsense_capture/DualSenseCapture.h"
#include "../client/hid_parser/DualSenseParser.h"

#include <cctype>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace
{
    using nimbus::controller::DualSenseTransport;
    using nimbus::controller::NimbusControllerCore;
    using nimbus::controller::NimbusControllerError;
    using nimbus::controller::NimbusControllerState;
    using nimbus::controller::ParseDualSenseInputReport;
    using nimbus::controller::PhysicalDeviceInfo;

    const char* TransportName(DualSenseTransport transport)
    {
        switch (transport)
        {
        case DualSenseTransport::Usb: return "USB";
        case DualSenseTransport::Bluetooth: return "Bluetooth";
        default: return "unknown";
        }
    }

    void PrintState(const NimbusControllerState& state, DualSenseTransport transport)
    {
        std::printf(
            "\n      %s\n   %s     %s\n      %s\n\n",
            state.triangle ? "T" : "+",
            state.square ? "S" : "[]",
            state.circle ? "O" : "o",
            state.cross ? "X" : "x");
        std::printf(
            "L Stick %3u,%3u    R Stick %3u,%3u\nL2 %3u            R2 %3u\n",
            state.leftStickX, state.leftStickY,
            state.rightStickX, state.rightStickY,
            state.l2, state.r2);
        std::printf(
            "L1=%d R1=%d L3=%d R3=%d Create=%d Options=%d PS=%d Mute=%d Touch=%d\n",
            state.l1, state.r1, state.l3, state.r3,
            state.create, state.options, state.ps, state.mute, state.touchpad);
        std::printf(
            "D-Pad U=%d D=%d L=%d R=%d  Touch1 %s %u,%u  Touch2 %s %u,%u\n",
            state.dpadUp, state.dpadDown, state.dpadLeft, state.dpadRight,
            state.touch1.active ? "on" : "off", state.touch1.x, state.touch1.y,
            state.touch2.active ? "on" : "off", state.touch2.x, state.touch2.y);
        std::printf(
            "IMU g=%d,%d,%d a=%d,%d,%d  battery %u%% charge=%u  %s\n",
            state.imu.gyroX, state.imu.gyroY, state.imu.gyroZ,
            state.imu.accelX, state.imu.accelY, state.imu.accelZ,
            state.battery.percent,
            static_cast<unsigned>(state.battery.charge),
            TransportName(transport));
    }

    bool ParseHexNibble(char c, uint8_t* out)
    {
        if (c >= '0' && c <= '9') { *out = static_cast<uint8_t>(c - '0'); return true; }
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (c >= 'a' && c <= 'f') { *out = static_cast<uint8_t>(c - 'a' + 10); return true; }
        return false;
    }

    std::vector<uint8_t> ParseHexBlob(const std::string& text)
    {
        std::vector<uint8_t> bytes;
        uint8_t hi = 0;
        bool haveHi = false;
        for (char c : text)
        {
            if (std::isspace(static_cast<unsigned char>(c)))
                continue;
            uint8_t nibble = 0;
            if (!ParseHexNibble(c, &nibble))
                continue;
            if (!haveHi)
            {
                hi = nibble;
                haveHi = true;
            }
            else
            {
                bytes.push_back(static_cast<uint8_t>((hi << 4) | nibble));
                haveHi = false;
            }
        }
        return bytes;
    }

    int RunParseHex(const std::string& path)
    {
        std::string text;
        if (path == "-")
        {
            text.assign(
                std::istreambuf_iterator<char>(std::cin),
                std::istreambuf_iterator<char>());
        }
        else
        {
            std::ifstream in(path);
            if (!in)
            {
                std::cerr << "[ERROR] cannot read " << path << "\n";
                return 1;
            }
            text.assign(
                std::istreambuf_iterator<char>(in),
                std::istreambuf_iterator<char>());
        }
        const std::vector<uint8_t> bytes = ParseHexBlob(text);
        const auto parsed = ParseDualSenseInputReport(
            bytes.data(), bytes.size(), 1, 0);
        if (parsed.error != NimbusControllerError::None)
        {
            std::cerr << "[ERROR] parse failed: "
                      << nimbus::controller::ToString(parsed.error) << "\n";
            return 1;
        }
        PrintState(parsed.state, parsed.transport);
        return 0;
    }

    int RunList()
    {
        const auto devices = nimbus::controller::EnumeratePhysicalDualSense();
        if (devices.empty())
        {
            std::cout << "[INFO] no DualSense controllers found\n";
            return 0;
        }
        for (const auto& device : devices)
        {
            std::printf(
                "[INFO] id=%u vid=%04X pid=%04X %s %s %s\n",
                device.deviceId,
                device.vid,
                device.pid,
                TransportName(device.transport),
                device.edge ? "Edge" : "standard",
                device.instanceId.c_str());
        }
        return 0;
    }

    int RunLive(uint32_t index, uint32_t maxFrames)
    {
        const auto devices = nimbus::controller::EnumeratePhysicalDualSense();
        if (index >= devices.size())
        {
            std::cerr << "[ERROR] controller index out of range\n";
            return 1;
        }
        const PhysicalDeviceInfo& device = devices[index];
        std::printf(
            "[INFO] DualSense connected  Transport: %s  Device initialized\n",
            TransportName(device.transport));
        std::fflush(stdout);
        nimbus::controller::PhysicalHidSession session;
        const NimbusControllerError opened = session.Open(device);
        if (opened != NimbusControllerError::None)
        {
            std::printf("[ERROR] HID open failed (%s)\n",
                        nimbus::controller::ToString(opened));
            return 1;
        }
        std::printf("[INFO] input report length=%u\n", session.InputReportLength());
        std::fflush(stdout);
        NimbusControllerCore core(device.deviceId);
        uint8_t buffer[128]{};
        uint32_t frames = 0;
        uint32_t timeouts = 0;
        for (;;)
        {
            size_t bytes = 0;
            const NimbusControllerError read =
                session.Read(buffer, sizeof(buffer), &bytes, 1000);
            if (read == NimbusControllerError::Timeout)
            {
                ++timeouts;
                if (timeouts == 1 || (timeouts % 5) == 0)
                {
                    std::printf("[WARN] waiting for HID report (%u s)\n", timeouts);
                }
                if (timeouts >= 8)
                {
                    std::printf("[ERROR] no input reports from this interface\n");
                    return 1;
                }
                continue;
            }
            timeouts = 0;
            if (read != NimbusControllerError::None)
            {
                std::printf("[WARN] Controller disconnected (%s)\n",
                            nimbus::controller::ToString(read));
                core.Neutralize();
                PrintState(core.State(), device.transport);
                return 0;
            }
            if (frames == 0)
            {
                std::printf("[DEBUG] raw len=%zu:", bytes);
                for (size_t i = 0; i < bytes && i < 24; ++i)
                    std::printf(" %02X", buffer[i]);
                if (bytes > 24)
                    std::printf(" ...");
                std::printf("\n");
            }
            const auto parsed = core.IngestRawReport(
                buffer, bytes, nimbus::controller::MonotonicMicros());
            if (parsed.error != NimbusControllerError::None)
            {
                std::printf("[WARN] %s\n",
                            nimbus::controller::ToString(parsed.error));
                continue;
            }
            PrintState(parsed.state, parsed.transport);
            ++frames;
            if (maxFrames != 0 && frames >= maxFrames)
                return 0;
        }
    }

    void Usage()
    {
        std::cout
            << "NimbusControllerDiagnostics\n"
            << "  --list\n"
            << "  --live [index] [--frames N]\n"
            << "  --parse-hex <file|->\n";
    }
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    if (argc < 2)
    {
        Usage();
        return 1;
    }
    const std::string cmd = argv[1];
    if (cmd == "--list")
        return RunList();
    if (cmd == "--live")
    {
        uint32_t index = 0;
        uint32_t frames = 0;
        for (int i = 2; i < argc; ++i)
        {
            const std::string arg = argv[i];
            if (arg == "--frames" && i + 1 < argc)
            {
                frames = static_cast<uint32_t>(std::stoul(argv[++i]));
                continue;
            }
            if (!arg.empty() && arg[0] != '-')
                index = static_cast<uint32_t>(std::stoul(arg));
        }
        return RunLive(index, frames);
    }
    if (cmd == "--parse-hex" && argc > 2)
        return RunParseHex(argv[2]);
    Usage();
    return 1;
}

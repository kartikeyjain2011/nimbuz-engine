#pragma once

#include <cstddef>
#include <cstdint>

namespace nimbus::controller
{
    // Physical DualSense identity — detection only, never the virtual device.
    inline constexpr uint16_t kPhysicalSonyVid        = 0x054C;
    inline constexpr uint16_t kPhysicalDualSensePid   = 0x0CE6;
    inline constexpr uint16_t kPhysicalDualSenseEdgePid = 0x0DF2;

    // Future virtual device — Nimbus-owned, DualSense-shaped HID.
    inline constexpr uint16_t kVirtualNimbusVid = 0x4E42;
    inline constexpr uint16_t kVirtualDualSensePid = 0x1005;
    inline constexpr uint16_t kVirtualDualSenseVersion = 0x0100;

    inline constexpr uint8_t  kUsbInputReportId = 0x01;
    inline constexpr size_t   kUsbInputReportSize = 64;
    inline constexpr uint8_t  kBtInputReportId = 0x31;
    inline constexpr size_t   kBtInputReportSize = 78;
    inline constexpr uint8_t  kUsbOutputReportId = 0x02;
    inline constexpr size_t   kUsbOutputReportSize = 63;
    inline constexpr uint8_t  kBtInputCrcSeed = 0xA1;
    inline constexpr uint8_t  kBtOutputReportId = 0x31;
    inline constexpr size_t   kBtOutputReportSize = 78;
    inline constexpr uint8_t  kBtOutputCrcSeed = 0xA2;

    enum class DualSenseTransport : uint8_t
    {
        Unknown = 0,
        Usb     = 1,
        Bluetooth = 2
    };

    inline bool IsPhysicalDualSense(uint16_t vid, uint16_t pid) noexcept
    {
        return vid == kPhysicalSonyVid &&
               (pid == kPhysicalDualSensePid || pid == kPhysicalDualSenseEdgePid);
    }
}

#pragma once

#include "../../common/NimbusControllerError.h"
#include "../hid_parser/DualSenseIds.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace nimbus::controller
{
    struct PhysicalDeviceInfo
    {
        uint32_t deviceId = 0;
        uint16_t vid = 0;
        uint16_t pid = 0;
        DualSenseTransport transport = DualSenseTransport::Unknown;
        bool connected = false;
        bool edge = false;
        std::string path;
        std::string instanceId;
        std::string serial;
    };

    std::vector<PhysicalDeviceInfo> EnumeratePhysicalDualSense();

    // Blocking overlapped read of one HID input report. timeoutMs 0 = default 50.
    // Prefer PhysicalHidSession for live capture — opening every report drops frames.
    NimbusControllerError ReadPhysicalReport(
        const PhysicalDeviceInfo& device,
        uint8_t* buffer,
        size_t capacity,
        size_t* bytesRead,
        uint32_t timeoutMs);

    class PhysicalHidSession
    {
    public:
        PhysicalHidSession();
        PhysicalHidSession(const PhysicalHidSession&) = delete;
        PhysicalHidSession& operator=(const PhysicalHidSession&) = delete;
        ~PhysicalHidSession();

        NimbusControllerError Open(const PhysicalDeviceInfo& device);
        NimbusControllerError Read(
            uint8_t* buffer,
            size_t capacity,
            size_t* bytesRead,
            uint32_t timeoutMs);
        void Close();
        bool IsOpen() const noexcept;
        uint16_t InputReportLength() const noexcept;

    private:
        struct Impl;
        Impl* m_impl = nullptr;
    };
}

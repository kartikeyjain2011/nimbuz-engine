#include "DualSenseCapture.h"

#ifndef _WIN32

namespace nimbus::controller
{
    std::vector<PhysicalDeviceInfo> EnumeratePhysicalDualSense()
    {
        return {};
    }

    NimbusControllerError ReadPhysicalReport(
        const PhysicalDeviceInfo&,
        uint8_t*,
        size_t,
        size_t*,
        uint32_t)
    {
        return NimbusControllerError::DeviceNotFound;
    }

    PhysicalHidSession::PhysicalHidSession() = default;
    PhysicalHidSession::~PhysicalHidSession() = default;

    NimbusControllerError PhysicalHidSession::Open(const PhysicalDeviceInfo&)
    {
        return NimbusControllerError::DeviceNotFound;
    }

    NimbusControllerError PhysicalHidSession::Read(
        uint8_t*, size_t, size_t*, uint32_t)
    {
        return NimbusControllerError::DeviceNotFound;
    }

    void PhysicalHidSession::Close() {}

    bool PhysicalHidSession::IsOpen() const noexcept { return false; }

    uint16_t PhysicalHidSession::InputReportLength() const noexcept { return 0; }
}

#endif

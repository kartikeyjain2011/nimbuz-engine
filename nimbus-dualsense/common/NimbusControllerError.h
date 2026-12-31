#pragma once

namespace nimbus::controller
{
    enum class NimbusControllerError
    {
        None = 0,
        DeviceNotFound,
        DeviceDisconnected,
        InvalidReport,
        UnsupportedReport,
        VirtualDeviceFailure,
        TransportFailure,
        AuthenticationFailure,
        Timeout,
        DuplicatePacket,
        StalePacket,
        MalformedPacket
    };

    inline const char* ToString(NimbusControllerError error) noexcept
    {
        switch (error)
        {
        case NimbusControllerError::None:                 return "None";
        case NimbusControllerError::DeviceNotFound:       return "DeviceNotFound";
        case NimbusControllerError::DeviceDisconnected:   return "DeviceDisconnected";
        case NimbusControllerError::InvalidReport:        return "InvalidReport";
        case NimbusControllerError::UnsupportedReport:    return "UnsupportedReport";
        case NimbusControllerError::VirtualDeviceFailure: return "VirtualDeviceFailure";
        case NimbusControllerError::TransportFailure:     return "TransportFailure";
        case NimbusControllerError::AuthenticationFailure:return "AuthenticationFailure";
        case NimbusControllerError::Timeout:              return "Timeout";
        case NimbusControllerError::DuplicatePacket:      return "DuplicatePacket";
        case NimbusControllerError::StalePacket:          return "StalePacket";
        case NimbusControllerError::MalformedPacket:      return "MalformedPacket";
        }
        return "Unknown";
    }
}

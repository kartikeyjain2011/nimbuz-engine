/*
 * NimbusStream SDK — Network Interface Enumeration
 * Namespace: nsdk::net
 *
 * Enumerates local network interfaces: IP addresses, MTU, link state.
 * Used for binding to specific interfaces and discovery.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <string>
#include <vector>
#include <cstdint>

namespace nsdk::net
{
    struct NetworkInterfaceInfo
    {
        std::string name;           // Interface name (e.g., "eth0", "Ethernet")
        std::string ipv4Address;    // IPv4 address string
        std::string ipv4Netmask;    // IPv4 netmask
        std::string ipv6Address;    // IPv6 address string (if available)
        std::string macAddress;     // MAC address (XX:XX:XX:XX:XX:XX)
        uint32_t    mtu = 0;        // Maximum transmission unit
        bool        isUp = false;   // Interface is up
        bool        isLoopback = false;
    };

    class NetworkInterface
    {
    public:
        /// Enumerate all network interfaces on the system.
        static std::vector<NetworkInterfaceInfo> Enumerate();

        /// Get the first non-loopback IPv4 address.
        static std::string GetDefaultIPv4Address();

        /// Get the interface name for a given IPv4 address.
        static std::string GetInterfaceForAddress(const std::string& ipv4Address);

        /// Check if an address is a loopback address.
        static bool IsLoopback(const std::string& address);

        /// Check if an address is a private/LAN address.
        static bool IsPrivateAddress(const std::string& address);
    };

} // namespace nsdk::net

/*
 * NimbusStream SDK — Socket Address Utilities Implementation
 * AMD ref: sdk/net/SocketAddress.cpp (ssdk::net)
 * Namespace: nsdk::net
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "SocketAddress.h"

#include <sstream>
#include <iomanip>
#include <cstring>

#ifdef __linux__
    #include <ifaddrs.h>
#endif

namespace nsdk::net
{
    // ─────────────────────────────────────────────────────────────────────────
    // DNS resolution
    // ─────────────────────────────────────────────────────────────────────────

    std::vector<IPv4Address> ResolveHostname(const std::string& host, uint16_t port)
    {
        std::vector<IPv4Address> results;

        struct addrinfo hints = {};
        hints.ai_family   = AF_INET;
        hints.ai_socktype = SOCK_STREAM;

        std::string service = std::to_string(port);
        struct addrinfo* dnsResults = nullptr;

        int rc = ::getaddrinfo(host.c_str(), service.c_str(), &hints, &dnsResults);
        if (rc != 0 || dnsResults == nullptr)
        {
            return results;
        }

        for (struct addrinfo* cur = dnsResults; cur != nullptr; cur = cur->ai_next)
        {
            if (cur->ai_family == AF_INET && cur->ai_addr != nullptr)
            {
                results.emplace_back(*cur->ai_addr);
            }
        }

        ::freeaddrinfo(dnsResults);
        return results;
    }

    IPv4Address ResolveFirst(const std::string& host, uint16_t port)
    {
        auto addrs = ResolveHostname(host, port);
        if (!addrs.empty())
        {
            return addrs.front();
        }
        return IPv4Address();
    }

    // ─────────────────────────────────────────────────────────────────────────
    // String conversion
    // ─────────────────────────────────────────────────────────────────────────

    std::string AddressToString(const Address& addr)
    {
        const sockaddr& sa = addr.ToSockAddr();
        if (sa.sa_family == AF_INET)
        {
            const auto& sin = reinterpret_cast<const sockaddr_in&>(sa);
            return SockAddrInToString(sin);
        }

        // Generic hex dump for unknown families
        std::ostringstream oss;
        oss << "Family(" << AddressFamilyToString(addr.GetAddressFamily()) << "), Data(";
        const unsigned char* ptr = reinterpret_cast<const unsigned char*>(&sa.sa_data);
        for (size_t i = 0; i < sizeof(sa.sa_data); ++i)
        {
            if (i > 0) oss << ':';
            oss << std::setfill('0') << std::setw(2) << std::hex
                << static_cast<unsigned int>(ptr[i]);
        }
        oss << ")";
        return oss.str();
    }

    std::string SockAddrInToString(const sockaddr_in& addr)
    {
        std::ostringstream oss;
        oss << inet_ntoa(addr.sin_addr) << ":" << ntohs(addr.sin_port);
        return oss.str();
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Address classification
    // ─────────────────────────────────────────────────────────────────────────

    bool IsBroadcastAddress(const Address& addr)
    {
        const sockaddr& sa = addr.ToSockAddr();
        if (sa.sa_family == AF_INET)
        {
            const auto& sin = reinterpret_cast<const sockaddr_in&>(sa);
            return sin.sin_addr.s_addr == INADDR_BROADCAST;
        }
        return false;
    }

    bool IsAnyAddress(const Address& addr)
    {
        const sockaddr& sa = addr.ToSockAddr();
        if (sa.sa_family == AF_INET)
        {
            const auto& sin = reinterpret_cast<const sockaddr_in&>(sa);
            return sin.sin_addr.s_addr == INADDR_ANY;
        }
        return false;
    }

    bool IsLoopbackAddress(const Address& addr)
    {
        const sockaddr& sa = addr.ToSockAddr();
        if (sa.sa_family == AF_INET)
        {
            const auto& sin = reinterpret_cast<const sockaddr_in&>(sa);
            uint32_t hostOrder = ntohl(sin.sin_addr.s_addr);
            return (hostOrder >> 24) == 127;
        }
        return false;
    }

    const char* AddressFamilyToString(AddressFamily family)
    {
        switch (family)
        {
        case AddressFamily::IPv4:   return "IPv4";
        case AddressFamily::IPv6:   return "IPv6";
#ifdef __linux__
        case AddressFamily::UNIX:   return "Unix";
#endif
        case AddressFamily::UNSPEC: return "Unspecified";
        default:                    return "Unknown";
        }
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Local interface enumeration (Linux)
    // ─────────────────────────────────────────────────────────────────────────

#ifdef __linux__
    std::vector<IPv4Address> GetLocalInterfaceAddresses()
    {
        std::vector<IPv4Address> results;

        struct ifaddrs* addrs = nullptr;
        if (::getifaddrs(&addrs) != 0)
        {
            return results;
        }

        for (struct ifaddrs* cur = addrs; cur != nullptr; cur = cur->ifa_next)
        {
            if (cur->ifa_addr == nullptr || cur->ifa_addr->sa_family != AF_INET)
            {
                continue;
            }
            results.emplace_back(*cur->ifa_addr);
        }

        ::freeifaddrs(addrs);
        return results;
    }
#endif

} // namespace nsdk::net

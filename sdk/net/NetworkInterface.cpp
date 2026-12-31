/*
 * NimbusStream SDK — Network Interface Enumeration (Implementation)
 * Namespace: nsdk::net
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "NetworkInterface.h"

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <WinSock2.h>
    #include <WS2tcpip.h>
    #include <iphlpapi.h>
    #pragma comment(lib, "iphlpapi.lib")
#else
    #include <ifaddrs.h>
    #include <net/if.h>
    #include <netinet/in.h>
    #include <arpa/inet.h>
    #include <sys/ioctl.h>
    #include <unistd.h>
    #include <cstring>
#endif

#include <sstream>
#include <iomanip>
#include <unordered_map>

namespace nsdk::net
{
    std::vector<NetworkInterfaceInfo> NetworkInterface::Enumerate()
    {
        std::vector<NetworkInterfaceInfo> interfaces;

#ifdef _WIN32
        ULONG bufSize = 15000;
        PIP_ADAPTER_ADDRESSES pAddresses = nullptr;
        ULONG flags = GAA_FLAG_INCLUDE_PREFIX;

        pAddresses = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(malloc(bufSize));
        if (pAddresses == nullptr) return interfaces;

        DWORD result = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr, pAddresses, &bufSize);
        if (result == ERROR_BUFFER_OVERFLOW)
        {
            free(pAddresses);
            pAddresses = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(malloc(bufSize));
            if (pAddresses == nullptr) return interfaces;
            result = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr, pAddresses, &bufSize);
        }

        if (result == NO_ERROR)
        {
            for (auto* pCur = pAddresses; pCur != nullptr; pCur = pCur->Next)
            {
                NetworkInterfaceInfo info;

                // Convert wide name to narrow
                char nameBuf[256] = {};
                WideCharToMultiByte(CP_UTF8, 0, pCur->FriendlyName, -1, nameBuf, sizeof(nameBuf), nullptr, nullptr);
                info.name = nameBuf;

                info.isUp = (pCur->OperStatus == IfOperStatusUp);
                info.mtu = pCur->Mtu;
                info.isLoopback = (pCur->IfType == IF_TYPE_SOFTWARE_LOOPBACK);

                // MAC address
                if (pCur->PhysicalAddressLength > 0)
                {
                    std::ostringstream mac;
                    for (ULONG i = 0; i < pCur->PhysicalAddressLength; ++i)
                    {
                        if (i > 0) mac << ":";
                        mac << std::hex << std::setfill('0') << std::setw(2)
                            << static_cast<int>(pCur->PhysicalAddress[i]);
                    }
                    info.macAddress = mac.str();
                }

                // IP addresses
                for (auto* pAddr = pCur->FirstUnicastAddress; pAddr != nullptr; pAddr = pAddr->Next)
                {
                    char addrBuf[INET6_ADDRSTRLEN] = {};
                    if (pAddr->Address.lpSockaddr->sa_family == AF_INET)
                    {
                        auto* sin = reinterpret_cast<sockaddr_in*>(pAddr->Address.lpSockaddr);
                        inet_ntop(AF_INET, &sin->sin_addr, addrBuf, sizeof(addrBuf));
                        info.ipv4Address = addrBuf;
                    }
                    else if (pAddr->Address.lpSockaddr->sa_family == AF_INET6)
                    {
                        auto* sin6 = reinterpret_cast<sockaddr_in6*>(pAddr->Address.lpSockaddr);
                        inet_ntop(AF_INET6, &sin6->sin6_addr, addrBuf, sizeof(addrBuf));
                        info.ipv6Address = addrBuf;
                    }
                }

                interfaces.push_back(std::move(info));
            }
        }

        free(pAddresses);

#else // Linux/POSIX
        struct ifaddrs* ifAddrList = nullptr;
        if (getifaddrs(&ifAddrList) != 0) return interfaces;

        // First pass: collect interface names
        std::unordered_map<std::string, NetworkInterfaceInfo> ifMap;

        for (auto* ifa = ifAddrList; ifa != nullptr; ifa = ifa->ifa_next)
        {
            if (ifa->ifa_name == nullptr) continue;

            std::string name = ifa->ifa_name;
            auto& info = ifMap[name];
            info.name = name;
            info.isUp = (ifa->ifa_flags & IFF_UP) != 0;
            info.isLoopback = (ifa->ifa_flags & IFF_LOOPBACK) != 0;

            if (ifa->ifa_addr == nullptr) continue;

            char addrBuf[INET6_ADDRSTRLEN] = {};
            if (ifa->ifa_addr->sa_family == AF_INET)
            {
                auto* sin = reinterpret_cast<sockaddr_in*>(ifa->ifa_addr);
                inet_ntop(AF_INET, &sin->sin_addr, addrBuf, sizeof(addrBuf));
                info.ipv4Address = addrBuf;

                if (ifa->ifa_netmask != nullptr)
                {
                    auto* mask = reinterpret_cast<sockaddr_in*>(ifa->ifa_netmask);
                    inet_ntop(AF_INET, &mask->sin_addr, addrBuf, sizeof(addrBuf));
                    info.ipv4Netmask = addrBuf;
                }
            }
            else if (ifa->ifa_addr->sa_family == AF_INET6)
            {
                auto* sin6 = reinterpret_cast<sockaddr_in6*>(ifa->ifa_addr);
                inet_ntop(AF_INET6, &sin6->sin6_addr, addrBuf, sizeof(addrBuf));
                info.ipv6Address = addrBuf;
            }
        }

        freeifaddrs(ifAddrList);

        // Get MTU via ioctl
        int sock = socket(AF_INET, SOCK_DGRAM, 0);
        if (sock >= 0)
        {
            for (auto& [name, info] : ifMap)
            {
                struct ifreq ifr = {};
                std::strncpy(ifr.ifr_name, name.c_str(), IFNAMSIZ - 1);
                if (ioctl(sock, SIOCGIFMTU, &ifr) == 0)
                {
                    info.mtu = static_cast<uint32_t>(ifr.ifr_mtu);
                }
            }
            close(sock);
        }

        for (auto& [name, info] : ifMap)
        {
            interfaces.push_back(std::move(info));
        }
#endif

        return interfaces;
    }

    std::string NetworkInterface::GetDefaultIPv4Address()
    {
        auto interfaces = Enumerate();
        for (const auto& iface : interfaces)
        {
            if (iface.isUp && !iface.isLoopback && !iface.ipv4Address.empty())
            {
                return iface.ipv4Address;
            }
        }
        return "127.0.0.1";
    }

    std::string NetworkInterface::GetInterfaceForAddress(const std::string& ipv4Address)
    {
        auto interfaces = Enumerate();
        for (const auto& iface : interfaces)
        {
            if (iface.ipv4Address == ipv4Address)
            {
                return iface.name;
            }
        }
        return "";
    }

    bool NetworkInterface::IsLoopback(const std::string& address)
    {
        return address == "127.0.0.1" || address == "::1" || address == "localhost";
    }

    bool NetworkInterface::IsPrivateAddress(const std::string& address)
    {
        // Check RFC 1918 private ranges
        if (address.substr(0, 3) == "10.") return true;
        if (address.substr(0, 8) == "192.168.") return true;
        if (address.substr(0, 4) == "172.")
        {
            // 172.16.0.0 - 172.31.255.255
            try
            {
                int second = std::stoi(address.substr(4, address.find('.', 4) - 4));
                return (second >= 16 && second <= 31);
            }
            catch (...) {}
        }
        return false;
    }

} // namespace nsdk::net

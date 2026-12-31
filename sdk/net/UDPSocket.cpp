/*
 * NimbusStream SDK — UDP Datagram Socket (Implementation)
 * AMD ref: sdk/net/DatagramSocket.cpp (ssdk::net::DatagramSocket, 498 lines)
 * Namespace: nsdk::net
 *
 * UDP sendto/recvfrom with:
 *   - Address family validation on SendTo (dest must match socket family)
 *   - Broadcast to all NIC broadcast addresses
 *   - NIC enumeration via GetAdaptersAddresses (Win) / getifaddrs (Linux)
 *   - Static NIC cache with configurable update interval
 *   - Multicast join/leave, buffer sizing, SO_REUSEADDR
 *
 * OCI deployment note: On OCI bare-metal GPU hosts behind OCI load
 * balancers with Cloudflare Tunnel, broadcast is used for local
 * service discovery only (not routed through the tunnel).
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "UDPSocket.h"

#ifdef _WIN32
    #include <WS2tcpip.h>
    #include <iphlpapi.h>
    #pragma comment(lib, "iphlpapi.lib")
#else
    #include <ifaddrs.h>
    #include <net/if.h>
    #include <netinet/in.h>
    #include <arpa/inet.h>
    #include <cstring>
#endif

#include <memory>

// Default NIC list update interval in seconds.
// NIC enumeration on Windows (GetAdaptersAddresses) can take up to 25ms
// on slower CPUs, so avoid calling it on every broadcast.
static constexpr time_t NIC_LIST_UPDATE_INTERVAL = 1;

namespace nsdk::net
{
    // ═════════════════════════════════════════════════════════════════════════
    // Static NIC cache — shared across all UDPSocket instances
    // ═════════════════════════════════════════════════════════════════════════

    UDPSocket::AddressVector    UDPSocket::s_BroadcastAddrs;
    std::recursive_mutex                  UDPSocket::s_NICMutex;
    time_t                      UDPSocket::s_NICsUpdatedTime   = 0;
    time_t                      UDPSocket::s_NICsUpdateInterval = NIC_LIST_UPDATE_INTERVAL;

    // ═════════════════════════════════════════════════════════════════════════
    // Construction / Destruction
    // ═════════════════════════════════════════════════════════════════════════

    UDPSocket::UDPSocket(AddressFamily family)
        : Socket(family, SocketType::DATAGRAM, SocketProtocol::UDP)
    {
    }

    UDPSocket::~UDPSocket() = default;

    // ═════════════════════════════════════════════════════════════════════════
    // SendTo — with address family validation (AMD pattern)
    // ═════════════════════════════════════════════════════════════════════════

    SocketResult UDPSocket::SendTo(const void* buf, size_t size, const Address& dest,
                                   size_t* bytesSent, int flags)
    {
        if (bytesSent != nullptr) *bytesSent = 0;

        if (m_Socket == INVALID_SOCKET)
        {
            return SocketResult::SOCKET_NOT_OPEN;
        }
        if (buf == nullptr)
        {
            return SocketResult::INVALID_ARG;
        }
        if (size == 0)
        {
            return SocketResult::INVALID_ARG;
        }

        // ── Address family validation (AMD: to.GetAddressFamily() != m_AddrFamily) ──
        if (dest.GetAddressFamily() != m_AddrFamily)
        {
            return SocketResult::INVALID_ARG;
        }

#ifdef __linux__
        flags |= MSG_NOSIGNAL;
#endif

        int sent = ::sendto(m_Socket, static_cast<const char*>(buf),
                            static_cast<int>(size), flags,
                            &dest.ToSockAddr(), static_cast<int>(dest.GetSize()));

        if (sent <= 0)
        {
            return MapOSError(GetLastOSError());
        }

        if (bytesSent != nullptr) *bytesSent = static_cast<size_t>(sent);
        return SocketResult::OK;
    }

    // ═════════════════════════════════════════════════════════════════════════
    // ReceiveFrom
    // ═════════════════════════════════════════════════════════════════════════

    SocketResult UDPSocket::ReceiveFrom(void* buf, size_t size, size_t* bytesReceived,
                                        Address::Ptr& sender, int flags)
    {
        if (bytesReceived != nullptr) *bytesReceived = 0;

        if (m_Socket == INVALID_SOCKET)
        {
            return SocketResult::SOCKET_NOT_OPEN;
        }
        if (buf == nullptr)
        {
            return SocketResult::INVALID_ARG;
        }
        if (size == 0)
        {
            return SocketResult::INVALID_ARG;
        }

        sockaddr_storage senderAddr = {};
        socklen_t addrLen = sizeof(senderAddr);

        int received = ::recvfrom(m_Socket, static_cast<char*>(buf),
                                  static_cast<int>(size), flags,
                                  reinterpret_cast<sockaddr*>(&senderAddr), &addrLen);

        if (received <= 0)
        {
            if (received == 0)
            {
                return SocketResult::CONNECTION_CLOSED;
            }
            return MapOSError(GetLastOSError());
        }

        if (bytesReceived != nullptr) *bytesReceived = static_cast<size_t>(received);

        // Create sender address from the received sockaddr
        if (senderAddr.ss_family == AF_INET)
        {
            sender = std::make_shared<IPv4Address>(
                reinterpret_cast<const sockaddr&>(senderAddr));
        }
        else
        {
            sender = std::make_shared<Address>(
                reinterpret_cast<const sockaddr&>(senderAddr));
        }

        return SocketResult::OK;
    }

    // ═════════════════════════════════════════════════════════════════════════
    // Broadcast — sends to all NIC broadcast addresses (AMD pattern)
    // ═════════════════════════════════════════════════════════════════════════

    SocketResult UDPSocket::Broadcast(const void* buf, size_t size, uint16_t port,
                                      size_t* bytesSent, int flags)
    {
        SocketResult result = SocketResult::OK;

        // Refresh NIC cache if stale
        EnumerateNICs();

        // Snapshot the broadcast address list under lock
        AddressVector broadcastAddrs;
        {
            std::lock_guard<std::recursive_mutex> lock(s_NICMutex);
            broadcastAddrs = s_BroadcastAddrs;
        }

        // Send to each broadcast address
        for (const auto& addr : broadcastAddrs)
        {
            IPv4Address broadcastAddr(addr);
            broadcastAddr.SetPort(port);
            result = SendTo(buf, size, broadcastAddr, bytesSent, flags);
            // Continue sending to remaining NICs even if one fails.
            // Return the last result (AMD behavior).
        }

        return result;
    }

    // ═════════════════════════════════════════════════════════════════════════
    // SetNICDataExpiration — configure NIC cache refresh rate
    // ═════════════════════════════════════════════════════════════════════════

    void UDPSocket::SetNICDataExpiration(time_t expirationSec)
    {
        std::lock_guard<std::recursive_mutex> lock(s_NICMutex);
        s_NICsUpdateInterval = expirationSec;
    }

    // ═════════════════════════════════════════════════════════════════════════
    // EnumerateNICs — discover broadcast addresses for all active NICs
    //
    // Windows: GetAdaptersAddresses → compute broadcast from unicast + prefix
    // Linux:   getifaddrs → read ifa_broadaddr directly
    //
    // Results cached in s_BroadcastAddrs with s_NICsUpdateInterval TTL.
    // ═════════════════════════════════════════════════════════════════════════

    bool UDPSocket::EnumerateNICs()
    {
        time_t now = time(nullptr);

        std::lock_guard<std::recursive_mutex> lock(s_NICMutex);

        // Check if cache is still fresh
        if (s_NICsUpdateInterval > 0 && (now - s_NICsUpdatedTime) < s_NICsUpdateInterval)
        {
            return true; // Cache is still valid
        }

        s_NICsUpdatedTime = now;
        s_BroadcastAddrs.clear();

        bool result = true;

#ifdef _WIN32
        // ── Windows: GetAdaptersAddresses ────────────────────────────────
        DWORD rv = 0;
        ULONG bufSize = 100 * 1024; // 100KB default — enough for most systems
        ULONG family = AF_INET;
        ULONG flags = GAA_FLAG_INCLUDE_PREFIX
                    | GAA_FLAG_SKIP_DNS_SERVER
                    | GAA_FLAG_INCLUDE_ALL_INTERFACES;

        std::unique_ptr<uint8_t[]> buf;
        PIP_ADAPTER_ADDRESSES adapterAddresses = nullptr;
        bool retry = false;

        do
        {
            buf = std::make_unique<uint8_t[]>(bufSize);
            adapterAddresses = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.get());
            rv = GetAdaptersAddresses(family, flags, nullptr, adapterAddresses, &bufSize);

            switch (rv)
            {
            case ERROR_BUFFER_OVERFLOW:
                // bufSize was updated by the API — retry with the new size
                retry = true;
                result = false;
                break;
            case ERROR_SUCCESS:
                result = true;
                retry = false;
                break;
            default:
                result = false;
                retry = false;
                break;
            }
        } while (retry);

        if (result)
        {
            for (PIP_ADAPTER_ADDRESSES aa = adapterAddresses; aa != nullptr; aa = aa->Next)
            {
                // Only consider adapters that are up and have unicast addresses
                if (aa->OperStatus != IfOperStatusUp || aa->FirstUnicastAddress == nullptr)
                {
                    continue;
                }

                for (PIP_ADAPTER_UNICAST_ADDRESS uniAddr = aa->FirstUnicastAddress;
                     uniAddr != nullptr;
                     uniAddr = uniAddr->Next)
                {
                    if (uniAddr->Address.lpSockaddr->sa_family != AF_INET)
                    {
                        continue;
                    }

                    // Compute broadcast address: IP | ~netmask
                    unsigned long mask = 0;
                    ConvertLengthToIpv4Mask(uniAddr->OnLinkPrefixLength, &mask);

                    // Skip point-to-point links (mask == 0xFFFFFFFF → /32)
                    if (mask == 0xFFFFFFFF)
                    {
                        continue;
                    }

                    // Build broadcast address: set host bits to 1
                    sockaddr_in broadcastSin = {};
                    broadcastSin.sin_family = AF_INET;
                    broadcastSin.sin_addr.s_addr =
                        reinterpret_cast<sockaddr_in*>(uniAddr->Address.lpSockaddr)->sin_addr.s_addr
                        | (~mask);

                    Address broadcastAddress(reinterpret_cast<const sockaddr&>(broadcastSin));
                    s_BroadcastAddrs.push_back(broadcastAddress);
                }
            }
        }

#else
        // ── Linux / POSIX: getifaddrs ────────────────────────────────────
        struct ifaddrs* addrs = nullptr;

        if (getifaddrs(&addrs) != 0)
        {
            return false;
        }

        for (struct ifaddrs* ifa = addrs; ifa != nullptr; ifa = ifa->ifa_next)
        {
            if (ifa->ifa_addr == nullptr)
            {
                continue;
            }

            // Only IPv4 interfaces with broadcast capability
            if (ifa->ifa_addr->sa_family != AF_INET)
            {
                continue;
            }

            if (!(ifa->ifa_flags & IFF_BROADCAST))
            {
                continue;
            }

#if defined(__APPLE__)
            // macOS: broadcast address is in ifa_dstaddr
            if (ifa->ifa_dstaddr == nullptr)
            {
                continue;
            }
            Address broadcastAddress(*ifa->ifa_dstaddr);
#else
            // Linux: broadcast address is in ifa_ifu.ifu_broadaddr
            if (ifa->ifa_broadaddr == nullptr)
            {
                continue;
            }
            Address broadcastAddress(*ifa->ifa_broadaddr);
#endif

            s_BroadcastAddrs.push_back(broadcastAddress);
        }

        freeifaddrs(addrs);
#endif

        return result;
    }

    // ═════════════════════════════════════════════════════════════════════════
    // Socket options
    // ═════════════════════════════════════════════════════════════════════════

    SocketResult UDPSocket::SetBroadcast(bool enable)
    {
        int flag = enable ? 1 : 0;
        return SetSocketOpt(SOL_SOCKET, SO_BROADCAST, &flag, sizeof(flag));
    }

    SocketResult UDPSocket::SetMulticastTTL(int ttl)
    {
        if (m_AddrFamily == AddressFamily::IPv6)
        {
            int ttlVal = ttl;
            return SetSocketOpt(IPPROTO_IPV6, IPV6_MULTICAST_HOPS, &ttlVal, sizeof(ttlVal));
        }
        else
        {
            uint8_t ttlVal = static_cast<uint8_t>(ttl);
            return SetSocketOpt(IPPROTO_IP, IP_MULTICAST_TTL, &ttlVal, sizeof(ttlVal));
        }
    }

    SocketResult UDPSocket::JoinMulticastGroup(const std::string& groupAddr,
                                               const std::string& ifaceAddr)
    {
        if (m_AddrFamily == AddressFamily::IPv6)
        {
            struct ipv6_mreq mreq = {};
            inet_pton(AF_INET6, groupAddr.c_str(), &mreq.ipv6mr_multiaddr);
            mreq.ipv6mr_interface = 0; // Any interface
            return SetSocketOpt(IPPROTO_IPV6, IPV6_JOIN_GROUP, &mreq, sizeof(mreq));
        }
        else
        {
            struct ip_mreq mreq = {};
            inet_pton(AF_INET, groupAddr.c_str(), &mreq.imr_multiaddr);
            inet_pton(AF_INET, ifaceAddr.c_str(), &mreq.imr_interface);
            return SetSocketOpt(IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq));
        }
    }

    SocketResult UDPSocket::LeaveMulticastGroup(const std::string& groupAddr,
                                                const std::string& ifaceAddr)
    {
        if (m_AddrFamily == AddressFamily::IPv6)
        {
            struct ipv6_mreq mreq = {};
            inet_pton(AF_INET6, groupAddr.c_str(), &mreq.ipv6mr_multiaddr);
            mreq.ipv6mr_interface = 0;
            return SetSocketOpt(IPPROTO_IPV6, IPV6_LEAVE_GROUP, &mreq, sizeof(mreq));
        }
        else
        {
            struct ip_mreq mreq = {};
            inet_pton(AF_INET, groupAddr.c_str(), &mreq.imr_multiaddr);
            inet_pton(AF_INET, ifaceAddr.c_str(), &mreq.imr_interface);
            return SetSocketOpt(IPPROTO_IP, IP_DROP_MEMBERSHIP, &mreq, sizeof(mreq));
        }
    }

    SocketResult UDPSocket::SetReceiveBufferSize(int size)
    {
        return SetSocketOpt(SOL_SOCKET, SO_RCVBUF, &size, sizeof(size));
    }

    SocketResult UDPSocket::SetSendBufferSize(int size)
    {
        return SetSocketOpt(SOL_SOCKET, SO_SNDBUF, &size, sizeof(size));
    }

    SocketResult UDPSocket::SetReuseAddr(bool enable)
    {
        int flag = enable ? 1 : 0;
        return SetSocketOpt(SOL_SOCKET, SO_REUSEADDR, &flag, sizeof(flag));
    }

} // namespace nsdk::net

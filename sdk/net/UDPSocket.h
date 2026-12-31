/*
 * NimbusStream SDK — UDP Datagram Socket
 * AMD ref: sdk/net/DatagramSocket.h (ssdk::net::DatagramSocket)
 * Namespace: nsdk::net
 *
 * UDP socket with sendto/recvfrom, multicast join/leave, broadcast
 * to all NIC broadcast addresses, and static NIC cache with
 * configurable update interval.
 *
 * Used for discovery (mDNS) and low-latency signaling where
 * reliability is handled at the application layer.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "Socket.h"

#include <vector>
#include <mutex>
#include <ctime>

namespace nsdk::net
{
    class UDPSocket : public Socket
    {
    public:
        typedef std::shared_ptr<UDPSocket> Ptr;

        explicit UDPSocket(AddressFamily family = AddressFamily::IPv4);
        ~UDPSocket() override;

        // ── Datagram I/O ─────────────────────────────────────────────────

        /// Send a datagram to a specific address.
        /// Validates that dest address family matches socket address family.
        SocketResult SendTo(const void* buf, size_t size, const Address& dest,
                            size_t* bytesSent = nullptr, int flags = 0);

        /// Receive a datagram. Returns sender address.
        SocketResult ReceiveFrom(void* buf, size_t size, size_t* bytesReceived,
                                 Address::Ptr& sender, int flags = 0);

        // ── Broadcast ────────────────────────────────────────────────────

        /// Broadcast a datagram to all NIC broadcast addresses on the given port.
        /// Enumerates NICs (with caching) and sends to each broadcast address.
        /// SO_BROADCAST must be enabled first via SetBroadcast(true).
        SocketResult Broadcast(const void* buf, size_t size, uint16_t port,
                               size_t* bytesSent = nullptr, int flags = 0);

        /// Set how frequently Broadcast() should re-enumerate NICs.
        /// Setting to 0 forces re-enumeration on every call.
        /// Use 0 carefully — NIC enumeration can take up to 25ms on Windows.
        /// Default: 1 second.
        static void SetNICDataExpiration(time_t expirationSec);

        // ── Socket options ───────────────────────────────────────────────

        /// Enable SO_BROADCAST for broadcast datagrams.
        SocketResult SetBroadcast(bool enable);

        /// Set multicast TTL (time-to-live / hop limit).
        SocketResult SetMulticastTTL(int ttl);

        /// Join a multicast group on a specific interface.
        SocketResult JoinMulticastGroup(const std::string& groupAddr,
                                        const std::string& ifaceAddr = "0.0.0.0");

        /// Leave a multicast group.
        SocketResult LeaveMulticastGroup(const std::string& groupAddr,
                                         const std::string& ifaceAddr = "0.0.0.0");

        /// Set receive buffer size (SO_RCVBUF).
        SocketResult SetReceiveBufferSize(int size);

        /// Set send buffer size (SO_SNDBUF).
        SocketResult SetSendBufferSize(int size);

        /// Enable/disable SO_REUSEADDR.
        SocketResult SetReuseAddr(bool enable);

    private:
        // Non-copyable
        UDPSocket(const UDPSocket&) = delete;
        UDPSocket& operator=(const UDPSocket&) = delete;

        /// Discover broadcast addresses for all active NICs.
        /// Uses GetAdaptersAddresses (Win) / getifaddrs (Linux).
        /// Results are cached in the static NIC list.
        static bool EnumerateNICs();

        // ── Static NIC cache (AMD pattern) ───────────────────────────────
        typedef std::vector<Address> AddressVector;

        static AddressVector    s_BroadcastAddrs;   // Cached broadcast addresses
        static std::recursive_mutex       s_NICMutex;          // Guards NIC cache
        static time_t           s_NICsUpdatedTime;   // Last enumeration timestamp
        static time_t           s_NICsUpdateInterval; // Cache TTL in seconds
    };

    // Compatibility alias: AMD SDK uses net::DatagramSocket, we use UDPSocket
    using DatagramSocket = UDPSocket;

} // namespace nsdk::net

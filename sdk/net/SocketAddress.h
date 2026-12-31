/*
 * NimbusStream SDK — Socket Address Utilities
 * AMD ref: sdk/net/SocketAddress.cpp (ssdk::net — address helpers)
 * Namespace: nsdk::net
 *
 * Extended address utilities: DNS resolution via getaddrinfo,
 * address-to-string formatting, broadcast detection, and
 * address comparison helpers that complement the Address /
 * IPv4Address classes in Socket.h.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "Socket.h"

#include <string>
#include <vector>

namespace nsdk::net
{
    // ─────────────────────────────────────────────────────────────────────────
    // Free-function address utilities
    // ─────────────────────────────────────────────────────────────────────────

    /// Resolve a hostname + service to a list of IPv4 addresses via getaddrinfo.
    /// Returns an empty vector on failure.
    std::vector<IPv4Address> ResolveHostname(const std::string& host, uint16_t port);

    /// Resolve a hostname to a single IPv4Address (first result).
    /// Returns a default-constructed address on failure.
    IPv4Address ResolveFirst(const std::string& host, uint16_t port);

    /// Convert a generic Address to a human-readable string.
    /// For IPv4: "x.x.x.x:port". For unknown families: hex dump.
    std::string AddressToString(const Address& addr);

    /// Convert a sockaddr_in to "x.x.x.x:port" string.
    std::string SockAddrInToString(const sockaddr_in& addr);

    /// Check if an Address represents a broadcast address (255.255.255.255).
    bool IsBroadcastAddress(const Address& addr);

    /// Check if an Address represents the any/wildcard address (0.0.0.0).
    bool IsAnyAddress(const Address& addr);

    /// Check if an Address represents a loopback address (127.x.x.x).
    bool IsLoopbackAddress(const Address& addr);

    /// Get the address family as a human-readable string.
    const char* AddressFamilyToString(AddressFamily family);

#ifdef __linux__
    /// Get all local interface addresses (IPv4).
    std::vector<IPv4Address> GetLocalInterfaceAddresses();
#endif

} // namespace nsdk::net

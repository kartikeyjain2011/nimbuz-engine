/*
 * NimbusStream SDK — UDP Datagram Client Implementation
 * AMD ref: sdk/net/DatagramClient.cpp (ssdk::net::DatagramClient)
 * Namespace: nsdk::net
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "DatagramClient.h"

namespace nsdk::net
{
    // ─────────────────────────────────────────────────────────────────────────
    // Construction / Destruction
    // ─────────────────────────────────────────────────────────────────────────

    DatagramClient::DatagramClient()
    {
    }

    DatagramClient::~DatagramClient()
    {
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Public Connect — creates a UDPSocket internally
    // ─────────────────────────────────────────────────────────────────────────

    ClientSession::Ptr DatagramClient::Connect(const Url& url, void* params)
    {
        m_ConnectSocket = std::make_shared<UDPSocket>();
        return Connect(url, m_ConnectSocket.get(), params);
    }

    ClientSession::Ptr DatagramClient::Connect(const Address& server, void* params)
    {
        m_ConnectSocket = std::make_shared<UDPSocket>();
        return Connect(server, m_ConnectSocket.get(), params);
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Protected Connect — uses an externally-provided socket
    // ─────────────────────────────────────────────────────────────────────────

    ClientSession::Ptr DatagramClient::Connect(const Address& server, Socket* socket, void* params)
    {
        ClientSession::Ptr session = OnCreateSession(server, socket, params);
        if (session)
        {
            session->Touch();
        }
        return session;
    }

    ClientSession::Ptr DatagramClient::Connect(const Url& url, Socket* socket, void* params)
    {
        Address peer;

        if (url.GetHost() != "*")
        {
            // Resolve the hostname to an IPv4 address
            peer = IPv4Address(url.GetHost(), url.GetPort());
        }
        else
        {
            // Wildcard host → broadcast address
            if (socket->GetAddressFamily() == AddressFamily::IPv4)
            {
                peer = IPv4Address("255.255.255.255", url.GetPort());
            }
            else
            {
                return nullptr; // Broadcast only supported on IPv4
            }
        }

        return Connect(peer, socket, params);
    }

} // namespace nsdk::net

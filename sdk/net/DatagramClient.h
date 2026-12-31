/*
 * NimbusStream SDK — UDP Datagram Client
 * AMD ref: sdk/net/DatagramClient.h (ssdk::net::DatagramClient)
 * Namespace: nsdk::net
 *
 * UDP client that creates a UDPSocket and connects to a server
 * address (or broadcast). Delegates session creation to a virtual
 * factory method so transport layers can provide custom sessions.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "Url.h"
#include "UDPSocket.h"
#include "ClientSession.h"
#include "SocketAddress.h"

#include <memory>
#include <mutex>

namespace nsdk::net
{
    class DatagramClient
    {
    public:
        typedef std::shared_ptr<DatagramClient> Ptr;

        virtual ~DatagramClient();

        /// Connect to a server specified by URL. Creates a UDPSocket internally.
        virtual ClientSession::Ptr Connect(const Url& url, void* params = nullptr);

        /// Connect to a server specified by address. Creates a UDPSocket internally.
        virtual ClientSession::Ptr Connect(const Address& server, void* params = nullptr);

    protected:
        DatagramClient();

        /// Connect using an externally-provided socket.
        virtual ClientSession::Ptr Connect(const Url& url, Socket* socket, void* params);
        virtual ClientSession::Ptr Connect(const Address& server, Socket* socket, void* params);

        /// Factory method: subclasses create their specific session type.
        virtual ClientSession::Ptr OnCreateSession(const Address& peer, Socket* socket, void* params) = 0;

    private:
        DatagramClient(const DatagramClient&) = delete;
        DatagramClient& operator=(const DatagramClient&) = delete;

    protected:
        UDPSocket::Ptr  m_ConnectSocket;
        std::recursive_mutex      m_Guard;
    };

} // namespace nsdk::net

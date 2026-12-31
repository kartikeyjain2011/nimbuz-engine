/*
 * NimbusStream SDK — UDP Datagram Client Session
 * AMD ref: sdk/net/DatagramClientSession.h (ssdk::net::DatagramClientSession)
 * Namespace: nsdk::net
 *
 * UDP-specific client session. Implements ProcessIncomingMessages()
 * using recvfrom for datagram-oriented receive. Each datagram is
 * delivered as a complete message (no framing needed).
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "ClientSession.h"
#include "UDPSocket.h"

namespace nsdk::net
{
    class DatagramClientSession : public ClientSession
    {
    public:
        typedef std::shared_ptr<DatagramClientSession> Ptr;

        virtual ~DatagramClientSession() = default;

    protected:
        DatagramClientSession(Socket* socket, const Address& peer, size_t receiveBufSize);

        /// Called when a complete datagram has been received.
        /// @param data         Pointer to the datagram payload.
        /// @param size         Size of the datagram in bytes.
        /// @param receivedFrom Address of the sender.
        virtual Result OnDataReceived(const void* data, size_t size, const Address& receivedFrom) = 0;

        /// Read a single datagram from the socket.
        virtual Result ReadIncoming(Socket* sock, char* buf, size_t bufSize,
                                    size_t* bytesReceived, Address::Ptr& receivedFrom);

        /// Implements the datagram-specific receive logic.
        Result ProcessIncomingMessages() override;
    };

} // namespace nsdk::net

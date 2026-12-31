/*
 * NimbusStream SDK — UDP Datagram Client Session Implementation
 * AMD ref: sdk/net/DatagramClientSession.cpp (ssdk::net::DatagramClientSession)
 * Namespace: nsdk::net
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "DatagramClientSession.h"
#include "SocketAddress.h"

namespace nsdk::net
{
    // ─────────────────────────────────────────────────────────────────────────
    // Construction
    // ─────────────────────────────────────────────────────────────────────────

    DatagramClientSession::DatagramClientSession(Socket* socket, const Address& peer, size_t receiveBufSize)
        : ClientSession(socket, peer, receiveBufSize)
    {
    }

    // ─────────────────────────────────────────────────────────────────────────
    // ReadIncoming — receive a single datagram via recvfrom
    // ─────────────────────────────────────────────────────────────────────────

    DatagramClientSession::Result DatagramClientSession::ReadIncoming(
        Socket* sock, char* buf, size_t bufSize,
        size_t* bytesReceived, Address::Ptr& receivedFrom)
    {
        // static_cast: libwebrtc requires -fno-rtti, so dynamic_cast is unavailable.
        // DatagramClientSession always receives a UDPSocket from the network layer.
        auto udpSocket = static_cast<UDPSocket*>(sock);
        if (!udpSocket)
        {
            return Result::RECEIVE_FAILED;
        }

        SocketResult sockResult = udpSocket->ReceiveFrom(buf, bufSize, bytesReceived, receivedFrom);

        switch (sockResult)
        {
        case SocketResult::OK:
            // Validate the sender: must match our peer or be a broadcast response
            if (receivedFrom)
            {
                bool peerMatch = (*receivedFrom == m_Peer);
                bool isBroadcast = IsBroadcastAddress(m_Peer);
                if (!peerMatch && !isBroadcast)
                {
                    return Result::INVALID_PEER;
                }
            }
            return Result::OK;

        default:
            return Result::RECEIVE_FAILED;
        }
    }

    // ─────────────────────────────────────────────────────────────────────────
    // ProcessIncomingMessages — read one datagram and dispatch
    // ─────────────────────────────────────────────────────────────────────────

    ClientSession::Result DatagramClientSession::ProcessIncomingMessages()
    {
        size_t bytesReceived = 0;
        Address::Ptr receivedFrom;

        Result result = ReadIncoming(m_Socket.get(), m_ReceiveBuf.get(),
                                     m_ReceiveBufSize, &bytesReceived, receivedFrom);

        if (result == Result::OK && bytesReceived > 0)
        {
            Touch();
            Address senderAddr;
            if (receivedFrom)
            {
                senderAddr = *receivedFrom;
            }
            result = OnDataReceived(m_ReceiveBuf.get(), bytesReceived, senderAddr);
        }

        return result;
    }

} // namespace nsdk::net

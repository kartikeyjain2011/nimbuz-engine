/*
 * NimbusStream SDK — TCP Stream Client Session Implementation
 * AMD ref: sdk/net/StreamClientSession.cpp (ssdk::net::StreamClientSession)
 * Namespace: nsdk::net
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "StreamClientSession.h"

#include <cstring>

namespace nsdk::net
{
    // ─────────────────────────────────────────────────────────────────────────
    // Construction / Destruction
    // ─────────────────────────────────────────────────────────────────────────

    StreamClientSession::StreamClientSession(Socket* socket, const Address& peer, size_t receiveBufSize)
        : ClientSession(socket, peer, receiveBufSize)
    {
    }

    StreamClientSession::~StreamClientSession()
    {
        StopReceiveLoop();
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Background receive thread
    // ─────────────────────────────────────────────────────────────────────────

    void StreamClientSession::StartReceiveLoop()
    {
        if (m_ReceiveRunning.load())
        {
            return;
        }
        m_ReceiveRunning.store(true);
        m_ReceiveThread = std::thread(&StreamClientSession::ReceiveThreadFunc, this);
    }

    void StreamClientSession::StopReceiveLoop()
    {
        m_ReceiveRunning.store(false);
        Terminate();
        if (m_ReceiveThread.joinable())
        {
            m_ReceiveThread.join();
        }
    }

    void StreamClientSession::ReceiveThreadFunc()
    {
        while (m_ReceiveRunning.load() && !IsTerminated())
        {
            Result result = WaitForIncoming();
            if (result == Result::CONNECTION_TERMINATED ||
                result == Result::RECEIVE_FAILED)
            {
                break;
            }
            // TIMEOUT and OK are handled by the loop
        }
        m_ReceiveRunning.store(false);
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Length-prefixed message framing
    //
    // Wire format: [uint32_t length][payload bytes...]
    // The length field is the size of the payload only (network byte order).
    // ─────────────────────────────────────────────────────────────────────────

    StreamClientSession::Result StreamClientSession::ProcessIncomingMessages()
    {
        // Read whatever is available into the receive buffer
        size_t bytesReceived = 0;
        SocketResult sockResult = m_Socket->Receive(
            m_ReceiveBuf.get(), m_ReceiveBufSize, &bytesReceived);

        if (sockResult != SocketResult::OK || bytesReceived == 0)
        {
            return Result::RECEIVE_FAILED;
        }

        Touch();

        // Append to the frame accumulation buffer
        m_FrameBuffer.insert(m_FrameBuffer.end(),
                             m_ReceiveBuf.get(),
                             m_ReceiveBuf.get() + bytesReceived);

        // Process all complete frames in the buffer
        static constexpr size_t HEADER_SIZE = sizeof(uint32_t);

        while (m_FrameBuffer.size() >= HEADER_SIZE)
        {
            // Read the length prefix (network byte order)
            uint32_t netLen = 0;
            std::memcpy(&netLen, m_FrameBuffer.data(), HEADER_SIZE);
            uint32_t payloadLen = ntohl(netLen);

            // Sanity check: reject absurdly large frames
            static constexpr uint32_t MAX_FRAME_SIZE = 64 * 1024 * 1024; // 64 MB
            if (payloadLen > MAX_FRAME_SIZE)
            {
                m_FrameBuffer.clear();
                return Result::RECEIVE_FAILED;
            }

            // Wait for the full frame
            if (m_FrameBuffer.size() < HEADER_SIZE + payloadLen)
            {
                break; // Need more data
            }

            // Dispatch the complete message
            Result result = OnDataReceived(
                m_FrameBuffer.data() + HEADER_SIZE,
                payloadLen);

            // Remove the consumed frame from the buffer
            m_FrameBuffer.erase(
                m_FrameBuffer.begin(),
                m_FrameBuffer.begin() + HEADER_SIZE + payloadLen);

            if (result != Result::OK)
            {
                return result;
            }
        }

        return Result::OK;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Send a length-prefixed message
    // ─────────────────────────────────────────────────────────────────────────

    SocketResult StreamClientSession::SendMessage(const void* data, size_t size)
    {
        // Build the length prefix in network byte order
        uint32_t netLen = htonl(static_cast<uint32_t>(size));

        // Send the header
        size_t headerSent = 0;
        auto tcpSocket = std::static_pointer_cast<TCPSocket>(m_Socket);
        if (tcpSocket)
        {
            SocketResult result = tcpSocket->SendAll(&netLen, sizeof(netLen));
            if (result != SocketResult::OK)
            {
                return result;
            }
            return tcpSocket->SendAll(data, size);
        }

        // Fallback: use base Send for non-TCP sockets
        SocketResult result = ClientSession::Send(&netLen, sizeof(netLen), &headerSent);
        if (result != SocketResult::OK)
        {
            return result;
        }

        size_t payloadSent = 0;
        return ClientSession::Send(data, size, &payloadSent);
    }

} // namespace nsdk::net

/*
 * NimbusStream SDK — TCP Stream Server Session Implementation
 * AMD ref: sdk/net/StreamServerSession.cpp (ssdk::net::StreamServerSession)
 * Namespace: nsdk::net
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "StreamServerSession.h"

#include <cstring>

namespace nsdk::net
{
    // ─────────────────────────────────────────────────────────────────────────
    // Construction / Destruction
    // ─────────────────────────────────────────────────────────────────────────

    StreamServerSession::StreamServerSession(Socket* socket)
        : m_Socket(socket, [](Socket*){})   // non-owning shared_ptr
        , m_LastActivityTime(Clock::now())
    {
        if (socket && socket->GetPeerAddress())
        {
            m_PeerAddr = *socket->GetPeerAddress();
        }
    }

    StreamServerSession::~StreamServerSession()
    {
        Terminate();
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Lifecycle
    // ─────────────────────────────────────────────────────────────────────────

    void StreamServerSession::Terminate()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (m_Terminated.exchange(true))
        {
            return; // Already terminated
        }
        if (m_Socket)
        {
            m_Socket->Close();
        }
    }

    void StreamServerSession::Touch()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_LastActivityTime = Clock::now();
    }

    double StreamServerSession::GetIdleSeconds() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return std::chrono::duration<double>(Clock::now() - m_LastActivityTime).count();
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Length-prefixed message framing (same wire format as StreamClientSession)
    //
    // Wire format: [uint32_t length (network order)][payload bytes...]
    // ─────────────────────────────────────────────────────────────────────────

    bool StreamServerSession::ReceiveAndProcess()
    {
        static constexpr size_t READ_BUF_SIZE = 65536;
        static constexpr size_t HEADER_SIZE   = sizeof(uint32_t);
        static constexpr uint32_t MAX_FRAME   = 64 * 1024 * 1024; // 64 MB

        char readBuf[READ_BUF_SIZE];
        size_t bytesReceived = 0;

        SocketResult sockResult = m_Socket->Receive(readBuf, READ_BUF_SIZE, &bytesReceived);
        if (sockResult != SocketResult::OK || bytesReceived == 0)
        {
            return false; // Connection lost or error
        }

        Touch();

        // Append to frame accumulation buffer
        m_FrameBuffer.insert(m_FrameBuffer.end(), readBuf, readBuf + bytesReceived);

        // Process all complete frames
        while (m_FrameBuffer.size() >= HEADER_SIZE)
        {
            uint32_t netLen = 0;
            std::memcpy(&netLen, m_FrameBuffer.data(), HEADER_SIZE);
            uint32_t payloadLen = ntohl(netLen);

            if (payloadLen > MAX_FRAME)
            {
                m_FrameBuffer.clear();
                return false; // Protocol error
            }

            if (m_FrameBuffer.size() < HEADER_SIZE + payloadLen)
            {
                break; // Need more data
            }

            OnMessageReceived(m_FrameBuffer.data() + HEADER_SIZE, payloadLen);

            m_FrameBuffer.erase(
                m_FrameBuffer.begin(),
                m_FrameBuffer.begin() + HEADER_SIZE + payloadLen);
        }

        return true;
    }

    SocketResult StreamServerSession::SendMessage(const void* data, size_t size)
    {
        uint32_t netLen = htonl(static_cast<uint32_t>(size));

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

        // Fallback for non-TCP sockets
        size_t sent = 0;
        SocketResult result = m_Socket->Send(&netLen, sizeof(netLen), &sent);
        if (result != SocketResult::OK)
        {
            return result;
        }
        return m_Socket->Send(data, size, &sent);
    }

} // namespace nsdk::net

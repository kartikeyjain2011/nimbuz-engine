/*
 * NimbusStream SDK — UDP Datagram Server Session Implementation
 * AMD ref: sdk/net/DatagramServerSession.cpp (ssdk::net::DatagramServerSession)
 * Namespace: nsdk::net
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "DatagramServerSession.h"

namespace nsdk::net
{
    // ─────────────────────────────────────────────────────────────────────────
    // Construction / Destruction
    // ─────────────────────────────────────────────────────────────────────────

    DatagramServerSession::DatagramServerSession(const Address& peer, UDPSocket* socket)
        : m_Peer(peer)
        , m_Socket(socket, [](UDPSocket*){})  // non-owning shared_ptr
        , m_LastActivityTime(Clock::now())
    {
    }

    DatagramServerSession::~DatagramServerSession()
    {
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Lifecycle
    // ─────────────────────────────────────────────────────────────────────────

    void DatagramServerSession::Terminate()
    {
        m_Terminated.store(true);
    }

    void DatagramServerSession::Touch()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_LastActivityTime = Clock::now();
    }

    double DatagramServerSession::GetIdleSeconds() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return std::chrono::duration<double>(Clock::now() - m_LastActivityTime).count();
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Send — sendto via the shared server socket
    // ─────────────────────────────────────────────────────────────────────────

    SocketResult DatagramServerSession::Send(const void* buf, size_t size, size_t* bytesSent)
    {
        if (m_Terminated.load())
        {
            return SocketResult::SOCKET_NOT_CONNECTED;
        }

        return m_Socket->SendTo(buf, size, m_Peer, bytesSent);
    }

} // namespace nsdk::net

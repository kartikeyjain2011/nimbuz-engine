/*
 * NimbusStream SDK — UDP Datagram Server Session
 * AMD ref: sdk/net/DatagramServerSession.h (ssdk::net::DatagramServerSession)
 * Namespace: nsdk::net
 *
 * Server-side session for a UDP peer. Unlike TCP sessions, the
 * server shares a single UDPSocket across all sessions and routes
 * datagrams by sender address. Each session tracks its peer and
 * provides abstract OnDataReceived() / OnTickNotify() callbacks.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "Session.h"
#include "UDPSocket.h"

#include <memory>
#include <mutex>
#include <atomic>
#include <chrono>

namespace nsdk::net
{
    class DatagramServerSession : public Session
    {
    public:
        typedef std::shared_ptr<DatagramServerSession> Ptr;

        DatagramServerSession(const Address& peer, UDPSocket* socket);
        virtual ~DatagramServerSession();

        // ── Interface (subclasses must implement) ────────────────────────────

        /// Called on each selector tick when no data arrived.
        virtual bool OnTickNotify() = 0;

        /// Called when a datagram is received from this session's peer.
        virtual void OnDataReceived(const void* data, size_t size, const Address& receivedFrom) = 0;

        // ── Send ─────────────────────────────────────────────────────────────

        /// Send a datagram to this session's peer via the shared server socket.
        SocketResult Send(const void* buf, size_t size, size_t* bytesSent);

        // ── Session state ────────────────────────────────────────────────────

        const Address& GetPeerAddress() const { return m_Peer; }

        void Terminate();
        bool IsTerminated() const { return m_Terminated.load(); }

        void Touch();
        double GetIdleSeconds() const;

    protected:
        Address                         m_Peer;
        UDPSocket::Ptr                  m_Socket;   // shared server socket (non-owning)
        std::atomic<bool>               m_Terminated{false};
        mutable std::recursive_mutex    m_Guard;

    private:
        using Clock     = std::chrono::steady_clock;
        using TimePoint = Clock::time_point;
        TimePoint m_LastActivityTime;
    };

} // namespace nsdk::net

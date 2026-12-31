/*
 * NimbusStream SDK — Abstract Client Session
 * AMD ref: sdk/net/ClientSession.h (ssdk::net::ClientSession)
 * Namespace: nsdk::net
 *
 * Base class for client-side sessions. Owns a Socket, provides
 * send/receive with timeout, and a selector-based wait loop.
 * Subclasses implement ProcessIncomingMessages() for protocol-
 * specific message framing (TCP stream vs UDP datagram).
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "Session.h"
#include "Socket.h"

#include <memory>
#include <mutex>
#include <atomic>
#include <chrono>

namespace nsdk::net
{
    class ClientSession : public Session
    {
    public:
        typedef std::shared_ptr<ClientSession> Ptr;

        enum class Result
        {
            OK,
            TIMEOUT,
            RECEIVE_FAILED,
            SEND_FAILED,
            INVALID_PEER,
            CONNECTION_TERMINATED,
            TICK
        };

        virtual ~ClientSession() = default;

        /// Terminate the session and close the underlying socket.
        virtual void Terminate();

        /// Block until data arrives or timeout. Dispatches to ProcessIncomingMessages().
        virtual Result WaitForIncoming();

        /// Send data through the session socket with selector-based write readiness.
        virtual SocketResult Send(const void* buf, size_t size, size_t* bytesSent, int flags = 0);

        /// Set the receive timeout in seconds.
        void SetTimeout(int timeoutSec);
        int  GetTimeout() const { return m_Timeout; }

        /// Get the underlying socket.
        Socket::Ptr GetSocket() { return m_Socket; }

        /// Set the receive buffer size (reallocates the internal buffer).
        void SetReceiveBufferSize(size_t size);

        /// Set the maximum fragment size for transmission.
        void SetTxMaxFragmentSize(size_t size) { m_TxMaxFragmentSize = size; }

        /// Get the peer address this session is connected to.
        const Address& GetPeerAddress() const { return m_Peer; }

        /// Update the last-activity timestamp.
        void Touch();

        /// Seconds since last Touch().
        double GetElapsedTimeSinceLastActivity() const;

        bool IsTerminated() const { return m_Terminated.load(); }

    protected:
        ClientSession(Socket* socket, const Address& peer, size_t receiveBufSize);

        /// Called on each selector tick when no data arrived. Return true if work was done.
        virtual bool OnTickNotify() = 0;

        /// Protocol-specific receive + dispatch. Called when data is available.
        virtual Result ProcessIncomingMessages() = 0;

        /// Called when the session times out.
        virtual void OnSessionTimeout() {}

    protected:
        Socket::Ptr                     m_Socket;
        Address                         m_Peer;
        std::unique_ptr<char[]>         m_ReceiveBuf;
        size_t                          m_ReceiveBufSize;
        size_t                          m_TxMaxFragmentSize;
        int                             m_Timeout = 100; // seconds
        std::atomic<bool>               m_Terminated{false};
        mutable std::recursive_mutex    m_Guard;

    private:
        using Clock     = std::chrono::steady_clock;
        using TimePoint = Clock::time_point;
        TimePoint m_LastActivityTime;
    };

} // namespace nsdk::net

/*
 * NimbusStream SDK — TCP Stream Server Session
 * AMD ref: sdk/net/StreamServerSession.h (ssdk::net::StreamServerSession)
 * Namespace: nsdk::net
 *
 * Server-side session for an accepted TCP connection. Owns the
 * accepted socket and provides abstract OnDataAvailable() for
 * protocol-specific message handling.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "Session.h"
#include "Socket.h"
#include "TCPSocket.h"

#include <memory>
#include <mutex>
#include <atomic>
#include <vector>
#include <chrono>

namespace nsdk::net
{
    class StreamServerSession : public Session
    {
    public:
        typedef std::shared_ptr<StreamServerSession> Ptr;

        StreamServerSession(Socket* socket);
        virtual ~StreamServerSession();

        /// Get the accepted client socket.
        Socket::Ptr GetSocket() { return m_Socket; }

        /// Called by the server when data is available on this session's socket.
        /// Subclasses implement protocol-specific receive + dispatch.
        virtual bool OnDataAvailable() = 0;

        /// Send a length-prefixed message to the connected client.
        SocketResult SendMessage(const void* data, size_t size);

        /// Receive and process one or more framed messages from the socket.
        /// Returns false if the connection was lost.
        bool ReceiveAndProcess();

        /// Terminate this session and close the socket.
        void Terminate();

        bool IsTerminated() const { return m_Terminated.load(); }

        /// Get the peer address of the connected client.
        const Address& GetPeerAddress() const { return m_PeerAddr; }

        /// Update last-activity timestamp.
        void Touch();

        /// Seconds since last Touch().
        double GetIdleSeconds() const;

    protected:
        /// Called when a complete framed message has been received.
        /// @param data     Pointer to the message payload.
        /// @param size     Size of the message payload in bytes.
        virtual void OnMessageReceived(const void* data, size_t size) = 0;

    protected:
        Socket::Ptr                     m_Socket;
        Address                         m_PeerAddr;
        std::vector<char>               m_FrameBuffer;
        std::atomic<bool>               m_Terminated{false};
        mutable std::recursive_mutex    m_Guard;

    private:
        using Clock     = std::chrono::steady_clock;
        using TimePoint = Clock::time_point;
        TimePoint m_LastActivityTime;
    };

} // namespace nsdk::net

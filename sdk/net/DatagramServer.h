/*
 * NimbusStream SDK — UDP Datagram Server
 * AMD ref: sdk/net/DatagramServer.h (ssdk::net::DatagramServer)
 * Namespace: nsdk::net
 *
 * UDP server that binds a UDPSocket and runs a recvfrom loop.
 * Routes incoming datagrams to existing sessions by sender address,
 * or creates new sessions via the OnCreateSession() factory.
 * Manages session timeouts and cleanup.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "UDPSocket.h"
#include "DatagramServerSession.h"
#include "SocketPoller.h"

#include <memory>
#include <vector>
#include <mutex>
#include <thread>
#include <atomic>

namespace nsdk::net
{
    class DatagramServer
    {
    public:
        typedef std::shared_ptr<DatagramServer> Ptr;

        enum class Result
        {
            OK,
            SERVER_SHUTDOWN,
            CLIENT_DISCONNECTED,
            SESSION_CREATE_FAILED,
            NO_LISTENING_SOCKET,
            RECEIVE_FAILED,
            MAX_CONNECTIONS_REACHED
        };

        virtual ~DatagramServer();

        /// Start the server receive loop in a background thread.
        Result Start();

        /// Stop the server and terminate all sessions.
        Result Shutdown();

        bool IsRunning() const { return m_Running.load(); }

        /// Get the bound socket.
        UDPSocket::Ptr GetSocket() const { return m_Socket; }

        /// Get the disconnect timeout in seconds.
        int GetDisconnectTimeout() const { return m_DisconnectTimeout; }

        /// Get current session count.
        size_t GetSessionCount() const;

    protected:
        DatagramServer(UDPSocket* socket, size_t maxDatagramSize,
                       size_t maxConnections, int disconnectTimeoutSec);

        /// Factory method: create a session for a new peer.
        /// @param peer     Address of the new client.
        /// @param socket   The server's shared UDP socket.
        /// @param data     Initial datagram data.
        /// @param dataSize Size of the initial datagram.
        virtual DatagramServerSession::Ptr OnCreateSession(
            const Address& peer, UDPSocket* socket,
            const void* data, size_t dataSize) = 0;

    private:
        DatagramServer(const DatagramServer&) = delete;
        DatagramServer& operator=(const DatagramServer&) = delete;

        /// Main receive loop (runs in m_AcceptThread).
        Result AcceptConnections();

        /// Process a single incoming datagram: route to session or create new.
        Result ProcessIncomingDatagram(uint8_t* buf);

        /// Tick all sessions and check for timeouts.
        void OnSelectorTimeout();

        /// Remove sessions that have exceeded the disconnect timeout.
        void CleanupTimedOutSessions();

        /// Find an existing session by peer address.
        DatagramServerSession::Ptr FindSession(const Address& peer) const;

        /// Register a new session.
        Result RegisterSession(DatagramServerSession::Ptr session);

    protected:
        UDPSocket::Ptr                              m_Socket;
        size_t                                      m_ReceiveBufferSize;
        size_t                                      m_MaxConnections;
        int                                         m_DisconnectTimeout; // seconds

    private:
        std::vector<DatagramServerSession::Ptr>     m_Sessions;
        mutable std::recursive_mutex                m_Guard;
        std::thread                                 m_AcceptThread;
        std::atomic<bool>                           m_Terminate{false};
        std::atomic<bool>                           m_Running{false};
    };

} // namespace nsdk::net

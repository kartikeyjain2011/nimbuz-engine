/*
 * NimbusStream SDK — Stream Client Orchestrator
 * AMD ref: sdk/net/Client.h + StreamClient.h
 * Namespace: nsdk::net
 *
 * Main streaming client: connects to server, negotiates session,
 * and orchestrates decode + present + input pipelines.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "TCPSocket.h"
#include "Session.h"

#include <string>
#include <memory>
#include <functional>
#include <atomic>
#include <thread>
#include <mutex>

namespace nsdk::net
{
    class StreamClient
    {
    public:
        typedef std::shared_ptr<StreamClient> Ptr;

        enum class ConnectionState
        {
            DISCONNECTED,
            CONNECTING,
            AUTHENTICATING,
            CONNECTED,
            STREAMING,
            RECONNECTING,
            CONN_ERROR
        };

        struct Config
        {
            std::string     serverAddress;
            uint16_t        serverPort      = 8080;
            std::string     authToken;
            int             connectTimeoutSec = 10;
            int             reconnectAttempts = 3;
            double          reconnectDelaySec = 2.0;
        };

        using StateCallback = std::function<void(ConnectionState)>;

        StreamClient();
        ~StreamClient();

        // Prevent copy
        StreamClient(const StreamClient&) = delete;
        StreamClient& operator=(const StreamClient&) = delete;

        // ── Lifecycle ────────────────────────────────────────────────────────

        /// Connect to the streaming server.
        bool Connect(const Config& config);

        /// Disconnect from the server.
        void Disconnect();

        /// Get current connection state.
        ConnectionState GetState() const;

        /// Get the session handle assigned by the server.
        Session::Handle GetSessionHandle() const noexcept { return m_SessionHandle; }

        // ── Callbacks ────────────────────────────────────────────────────────

        void SetOnStateChanged(StateCallback cb);

        // ── Queries ──────────────────────────────────────────────────────────

        bool IsConnected() const;
        const std::string& GetServerAddress() const { return m_Config.serverAddress; }
        uint16_t GetServerPort() const { return m_Config.serverPort; }

    private:
        bool DoConnect();
        bool DoAuthenticate();
        void SetState(ConnectionState state);

        Config              m_Config;
        ConnectionState     m_State = ConnectionState::DISCONNECTED;
        Session::Handle     m_SessionHandle = Session::INVALID_HANDLE;
        TCPSocket::Ptr      m_Socket;
        StateCallback       m_OnStateChanged;
        mutable std::recursive_mutex  m_Guard;
    };

} // namespace nsdk::net

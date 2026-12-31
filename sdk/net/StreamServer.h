/*
 * NimbusStream SDK — Stream Server Orchestrator
 * AMD ref: sdk/net/Server.h + StreamServer.h
 * Namespace: nsdk::net
 *
 * Main streaming server: binds transport + video + audio + input.
 * Manages the complete server-side pipeline lifecycle.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "ConnectionManager.h"
#include "AuthManager.h"
#include "HttpServer.h"

#include <string>
#include <memory>
#include <functional>
#include <atomic>

namespace nsdk::net
{
    class StreamServer
    {
    public:
        typedef std::shared_ptr<StreamServer> Ptr;

        struct Config
        {
            std::string     bindAddress     = "0.0.0.0";
            uint16_t        httpPort        = 8080;
            uint32_t        maxClients      = 4;
            double          idleTimeoutSec  = 300.0;
            bool            enableAuth      = true;
            bool            enableCORS      = true;
            bool            enablePINPairing = false;
        };

        /// Callback for client connection events.
        using ClientCallback = std::function<void(Session::Handle, const std::string& clientAddr)>;

        /// Callback for client disconnection events.
        using DisconnectCallback = std::function<void(Session::Handle)>;

        StreamServer();
        ~StreamServer();

        // Prevent copy
        StreamServer(const StreamServer&) = delete;
        StreamServer& operator=(const StreamServer&) = delete;

        // ── Lifecycle ────────────────────────────────────────────────────────

        /// Initialize and start the server with the given configuration.
        bool Start(const Config& config);

        /// Stop the server and disconnect all clients.
        void Stop();

        /// Check if the server is running.
        bool IsRunning() const noexcept { return m_Running.load(); }

        // ── Client management ────────────────────────────────────────────────

        /// Get the connection manager for direct session access.
        ConnectionManager::Ptr GetConnectionManager() const { return m_ConnMgr; }

        /// Get the auth manager for token/PIN configuration.
        AuthManager::Ptr GetAuthManager() const { return m_AuthMgr; }

        /// Get the HTTP server for adding custom routes.
        HttpServer::Ptr GetHttpServer() const { return m_HttpServer; }

        /// Get current number of connected clients.
        uint32_t GetClientCount() const;

        // ── Callbacks ────────────────────────────────────────────────────────

        void SetOnClientConnected(ClientCallback cb);
        void SetOnClientDisconnected(DisconnectCallback cb);

    private:
        void RegisterDefaultRoutes();

        Config                  m_Config;
        ConnectionManager::Ptr  m_ConnMgr;
        AuthManager::Ptr        m_AuthMgr;
        HttpServer::Ptr         m_HttpServer;
        ClientCallback          m_OnClientConnected;
        DisconnectCallback      m_OnClientDisconnected;
        std::atomic<bool>       m_Running{false};
    };

} // namespace nsdk::net

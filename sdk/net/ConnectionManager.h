/*
 * NimbusStream SDK — Connection Manager
 * AMD ref: sdk/net/ (connection management in Server/Client)
 * Namespace: nsdk::net
 *
 * Manages connection pool: max clients, connection limits,
 * idle timeout enforcement, and connection lifecycle events.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "Session.h"
#include "SessionStore.h"

#include <functional>
#include <mutex>
#include <thread>
#include <atomic>
#include <chrono>

namespace nsdk::net
{
    class ConnectionManager
    {
    public:
        typedef std::shared_ptr<ConnectionManager> Ptr;

        struct Config
        {
            uint32_t maxConnections     = 16;
            double   idleTimeoutSec     = 300.0;  // 5 minutes
            double   cleanupIntervalSec = 30.0;   // Check every 30s
        };

        using ConnectionCallback = std::function<void(Session::Handle)>;

        ConnectionManager();
        explicit ConnectionManager(const Config& config);
        ~ConnectionManager();

        // Prevent copy
        ConnectionManager(const ConnectionManager&) = delete;
        ConnectionManager& operator=(const ConnectionManager&) = delete;

        // ── Lifecycle ────────────────────────────────────────────────────────

        /// Start the cleanup timer thread.
        void Start();

        /// Stop the cleanup timer and disconnect all sessions.
        void Stop();

        // ── Connection management ────────────────────────────────────────────

        /// Accept a new connection. Returns session handle or INVALID_HANDLE.
        Session::Handle AcceptConnection(const std::string& clientAddress);

        /// Disconnect a specific session.
        bool Disconnect(Session::Handle handle);

        /// Disconnect all sessions.
        void DisconnectAll();

        /// Get the session store for direct access.
        SessionStore::Ptr GetSessionStore() const { return m_Store; }

        // ── Queries ──────────────────────────────────────────────────────────

        uint32_t GetActiveConnectionCount() const;
        bool IsAtCapacity() const;

        // ── Callbacks ────────────────────────────────────────────────────────

        void SetOnConnected(ConnectionCallback cb);
        void SetOnDisconnected(ConnectionCallback cb);

    private:
        void CleanupLoop();

        Config              m_Config;
        SessionStore::Ptr   m_Store;
        ConnectionCallback  m_OnConnected;
        ConnectionCallback  m_OnDisconnected;
        std::thread         m_CleanupThread;
        std::atomic<bool>   m_Running{false};
        std::recursive_mutex          m_Guard;
    };

} // namespace nsdk::net

/*
 * NimbusStream SDK — Embedded HTTP Server
 * AMD ref: sdk/net/ (HTTP handling in server samples)
 * Namespace: nsdk::net
 *
 * Lightweight HTTP/1.1 server for REST API endpoints (signaling,
 * session management, stats). Runs on a dedicated thread, accepts
 * connections, parses requests, and dispatches to registered handlers.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "TCPSocket.h"
#include "HttpRequest.h"
#include "HttpResponse.h"

#include <functional>
#include <unordered_map>
#include <string>
#include <thread>
#include <vector>
#include <atomic>
#include <mutex>
#include <memory>

namespace nsdk::net
{
    class HttpServer
    {
    public:
        typedef std::shared_ptr<HttpServer> Ptr;

        /// Route handler: receives request, returns response.
        using RouteHandler = std::function<HttpResponse(const HttpRequest&)>;

        HttpServer();
        ~HttpServer();

        // Prevent copy
        HttpServer(const HttpServer&) = delete;
        HttpServer& operator=(const HttpServer&) = delete;

        // ── Configuration ────────────────────────────────────────────────────

        /// Register a route handler for a specific method + path.
        void Route(HttpRequest::Method method, const std::string& path, RouteHandler handler);

        /// Convenience: register GET handler.
        void Get(const std::string& path, RouteHandler handler);

        /// Convenience: register POST handler.
        void Post(const std::string& path, RouteHandler handler);

        /// Set CORS headers for all responses.
        void SetCORSEnabled(bool enable);

        // ── Lifecycle ────────────────────────────────────────────────────────

        /// Start listening on the given address and port.
        bool Start(const std::string& bindAddr, uint16_t port);

        /// Stop the server and close all connections.
        void Stop();

        /// Check if the server is running.
        bool IsRunning() const noexcept { return m_Running.load(); }

        /// Get the port the server is listening on.
        uint16_t GetPort() const noexcept { return m_Port; }

    private:
        void AcceptLoop();
        void HandleClient(TCPSocket::Ptr client);
        HttpResponse DispatchRequest(const HttpRequest& request);
        void AddCORSHeaders(HttpResponse& response) const;

        struct RouteKey
        {
            HttpRequest::Method method;
            std::string path;

            bool operator==(const RouteKey& other) const
            {
                return method == other.method && path == other.path;
            }
        };

        struct RouteKeyHash
        {
            size_t operator()(const RouteKey& key) const
            {
                return std::hash<int>()(static_cast<int>(key.method)) ^
                       (std::hash<std::string>()(key.path) << 1);
            }
        };

        std::unordered_map<RouteKey, RouteHandler, RouteKeyHash> m_Routes;
        TCPSocket::Ptr      m_ListenSocket;
        std::thread         m_AcceptThread;
        std::vector<std::thread> m_ClientThreads;
        std::atomic<bool>   m_Running{false};
        bool                m_CORSEnabled = false;
        uint16_t            m_Port = 0;
        std::recursive_mutex          m_Guard;
    };

} // namespace nsdk::net

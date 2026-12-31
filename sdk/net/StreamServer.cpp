/*
 * NimbusStream SDK — Stream Server Orchestrator (Implementation)
 * AMD ref: sdk/net/Server.cpp + StreamServer.cpp
 * Namespace: nsdk::net
 *
 * Initializes HTTP server, connection manager, auth manager,
 * and registers default REST API routes for session management.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "StreamServer.h"

#include <sstream>

namespace nsdk::net
{
    StreamServer::StreamServer()
        : m_ConnMgr(std::make_shared<ConnectionManager>())
        , m_AuthMgr(std::make_shared<AuthManager>())
        , m_HttpServer(std::make_shared<HttpServer>())
    {
    }

    StreamServer::~StreamServer()
    {
        Stop();
    }

    bool StreamServer::Start(const Config& config)
    {
        if (m_Running.load()) return false;

        m_Config = config;

        // Configure connection manager
        ConnectionManager::Config connConfig;
        connConfig.maxConnections = config.maxClients;
        connConfig.idleTimeoutSec = config.idleTimeoutSec;
        m_ConnMgr = std::make_shared<ConnectionManager>(connConfig);

        m_ConnMgr->SetOnConnected([this](Session::Handle handle) {
            if (m_OnClientConnected)
            {
                auto session = m_ConnMgr->GetSessionStore()->GetSession(handle);
                std::string addr = session ? session->GetClientAddress() : "";
                m_OnClientConnected(handle, addr);
            }
        });

        m_ConnMgr->SetOnDisconnected([this](Session::Handle handle) {
            if (m_OnClientDisconnected)
            {
                m_OnClientDisconnected(handle);
            }
        });

        m_ConnMgr->Start();

        // Configure auth
        if (config.enablePINPairing)
        {
            m_AuthMgr->SetPINPairingEnabled(true);
            m_AuthMgr->GenerateRandomPIN();
        }

        // Configure HTTP server
        m_HttpServer->SetCORSEnabled(config.enableCORS);
        RegisterDefaultRoutes();

        if (!m_HttpServer->Start(config.bindAddress, config.httpPort))
        {
            m_ConnMgr->Stop();
            return false;
        }

        m_Running.store(true);
        return true;
    }

    void StreamServer::Stop()
    {
        if (!m_Running.load()) return;

        m_Running.store(false);
        m_HttpServer->Stop();
        m_ConnMgr->Stop();
    }

    uint32_t StreamServer::GetClientCount() const
    {
        return m_ConnMgr->GetActiveConnectionCount();
    }

    void StreamServer::SetOnClientConnected(ClientCallback cb)
    {
        m_OnClientConnected = std::move(cb);
    }

    void StreamServer::SetOnClientDisconnected(DisconnectCallback cb)
    {
        m_OnClientDisconnected = std::move(cb);
    }

    void StreamServer::RegisterDefaultRoutes()
    {
        // GET /api/status — server status
        m_HttpServer->Get("/api/status", [this](const HttpRequest&) -> HttpResponse {
            std::ostringstream json;
            json << "{\"running\":" << (m_Running.load() ? "true" : "false")
                 << ",\"clients\":" << GetClientCount()
                 << ",\"maxClients\":" << m_Config.maxClients
                 << "}";
            return HttpResponse::JSON(json.str());
        });

        // POST /api/connect — request a new session
        m_HttpServer->Post("/api/connect", [this](const HttpRequest& req) -> HttpResponse {
            // Validate auth token if enabled
            if (m_Config.enableAuth)
            {
                std::string token = req.GetHeader("Authorization");
                if (token.empty())
                {
                    return HttpResponse::Unauthorized("Missing Authorization header");
                }

                // Strip "Bearer " prefix
                if (token.substr(0, 7) == "Bearer ")
                {
                    token = token.substr(7);
                }

                auto authResult = m_AuthMgr->ValidateToken(token);
                if (authResult != AuthManager::AuthResult::GRANTED)
                {
                    return HttpResponse::Unauthorized("Invalid token");
                }
            }

            // Accept connection
            std::string clientAddr = req.GetHeader("X-Forwarded-For");
            if (clientAddr.empty())
            {
                clientAddr = "unknown";
            }

            Session::Handle handle = m_ConnMgr->AcceptConnection(clientAddr);
            if (handle == Session::INVALID_HANDLE)
            {
                return HttpResponse(503, "{\"error\":\"Server at capacity\"}");
            }

            std::ostringstream json;
            json << "{\"sessionId\":" << handle << "}";
            return HttpResponse::JSON(json.str());
        });

        // POST /api/disconnect — disconnect a session
        m_HttpServer->Post("/api/disconnect", [this](const HttpRequest& req) -> HttpResponse {
            std::string sessionIdStr = req.GetQueryParam("sessionId");
            if (sessionIdStr.empty())
            {
                return HttpResponse::BadRequest("Missing sessionId parameter");
            }

            uint64_t sessionId = 0;
            try { sessionId = std::stoull(sessionIdStr); }
            catch (...) { return HttpResponse::BadRequest("Invalid sessionId"); }

            if (m_ConnMgr->Disconnect(sessionId))
            {
                return HttpResponse::JSON("{\"disconnected\":true}");
            }

            return HttpResponse::NotFound("Session not found");
        });

        // GET /api/sessions — list active sessions
        m_HttpServer->Get("/api/sessions", [this](const HttpRequest&) -> HttpResponse {
            auto sessions = m_ConnMgr->GetSessionStore()->GetActiveSessions();

            std::ostringstream json;
            json << "[";
            for (size_t i = 0; i < sessions.size(); ++i)
            {
                auto session = m_ConnMgr->GetSessionStore()->GetSession(sessions[i]);
                if (session)
                {
                    if (i > 0) json << ",";
                    json << "{\"id\":" << sessions[i]
                         << ",\"address\":\"" << session->GetClientAddress() << "\""
                         << ",\"duration\":" << session->GetDurationSeconds()
                         << ",\"idle\":" << session->GetIdleSeconds()
                         << "}";
                }
            }
            json << "]";
            return HttpResponse::JSON(json.str());
        });
    }

} // namespace nsdk::net

/*
 * NimbusStream SDK — Stream Client Orchestrator (Implementation)
 * AMD ref: sdk/net/Client.cpp + StreamClient.cpp
 * Namespace: nsdk::net
 *
 * Connects to server via HTTP, authenticates, and establishes
 * a streaming session. Supports reconnection with backoff.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "StreamClient.h"
#include "HttpRequest.h"
#include "HttpResponse.h"

#include <sstream>
#include <thread>
#include <chrono>
#include <cstring>

namespace nsdk::net
{
    StreamClient::StreamClient() = default;

    StreamClient::~StreamClient()
    {
        Disconnect();
    }

    bool StreamClient::Connect(const Config& config)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_State != ConnectionState::DISCONNECTED &&
            m_State != ConnectionState::CONN_ERROR)
        {
            return false;
        }

        m_Config = config;
        SetState(ConnectionState::CONNECTING);

        // Attempt connection with retries
        for (int attempt = 0; attempt <= config.reconnectAttempts; ++attempt)
        {
            if (DoConnect())
            {
                if (DoAuthenticate())
                {
                    SetState(ConnectionState::CONNECTED);
                    return true;
                }
            }

            if (attempt < config.reconnectAttempts)
            {
                SetState(ConnectionState::RECONNECTING);
                std::this_thread::sleep_for(
                    std::chrono::milliseconds(
                        static_cast<int64_t>(config.reconnectDelaySec * 1000)));
            }
        }

        SetState(ConnectionState::CONN_ERROR);
        return false;
    }

    void StreamClient::Disconnect()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_Socket)
        {
            m_Socket->Close();
            m_Socket.reset();
        }

        m_SessionHandle = Session::INVALID_HANDLE;
        SetState(ConnectionState::DISCONNECTED);
    }

    StreamClient::ConnectionState StreamClient::GetState() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_State;
    }

    bool StreamClient::IsConnected() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_State == ConnectionState::CONNECTED ||
               m_State == ConnectionState::STREAMING;
    }

    void StreamClient::SetOnStateChanged(StateCallback cb)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_OnStateChanged = std::move(cb);
    }

    bool StreamClient::DoConnect()
    {
        m_Socket = std::make_shared<TCPSocket>();
        m_Socket->SetTimeout(m_Config.connectTimeoutSec);

        SocketResult result = m_Socket->Connect(m_Config.serverAddress, m_Config.serverPort);
        if (result != SocketResult::OK)
        {
            m_Socket.reset();
            return false;
        }

        m_Socket->SetNoDelay(true);
        return true;
    }

    bool StreamClient::DoAuthenticate()
    {
        if (!m_Socket) return false;

        SetState(ConnectionState::AUTHENTICATING);

        // Build HTTP POST /api/connect request
        std::ostringstream req;
        req << "POST /api/connect HTTP/1.1\r\n"
            << "Host: " << m_Config.serverAddress << ":" << m_Config.serverPort << "\r\n"
            << "Content-Type: application/json\r\n"
            << "Content-Length: 0\r\n";

        if (!m_Config.authToken.empty())
        {
            req << "Authorization: Bearer " << m_Config.authToken << "\r\n";
        }

        req << "\r\n";

        std::string reqStr = req.str();
        SocketResult result = m_Socket->SendAll(reqStr.c_str(), reqStr.size());
        if (result != SocketResult::OK)
        {
            return false;
        }

        // Read response
        char buf[4096] = {};
        size_t received = 0;
        result = m_Socket->Receive(buf, sizeof(buf) - 1, &received);
        if (result != SocketResult::OK || received == 0)
        {
            return false;
        }

        std::string responseStr(buf, received);

        // Parse response — look for sessionId in JSON body
        size_t bodyStart = responseStr.find("\r\n\r\n");
        if (bodyStart == std::string::npos)
        {
            return false;
        }

        std::string body = responseStr.substr(bodyStart + 4);

        // Simple JSON parse for sessionId
        size_t idPos = body.find("\"sessionId\":");
        if (idPos == std::string::npos)
        {
            return false;
        }

        std::string idStr = body.substr(idPos + 12);
        try
        {
            m_SessionHandle = std::stoull(idStr);
        }
        catch (...)
        {
            return false;
        }

        return m_SessionHandle != Session::INVALID_HANDLE;
    }

    void StreamClient::SetState(ConnectionState state)
    {
        m_State = state;
        if (m_OnStateChanged)
        {
            m_OnStateChanged(state);
        }
    }

} // namespace nsdk::net

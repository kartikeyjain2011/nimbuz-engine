/*
 * NimbusStream SDK — Embedded HTTP Server (Implementation)
 * Namespace: nsdk::net
 *
 * Single-threaded accept loop with per-connection thread dispatch.
 * Parses HTTP/1.1 requests and routes to registered handlers.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "HttpServer.h"

#include <algorithm>
#include <cstring>

namespace
{
    static constexpr size_t MAX_REQUEST_SIZE = 64 * 1024; // 64KB max request
    static constexpr int    RECV_TIMEOUT_SEC = 5;
}

namespace nsdk::net
{
    HttpServer::HttpServer() = default;

    HttpServer::~HttpServer()
    {
        Stop();
    }

    void HttpServer::Route(HttpRequest::Method method, const std::string& path, RouteHandler handler)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Routes[{method, path}] = std::move(handler);
    }

    void HttpServer::Get(const std::string& path, RouteHandler handler)
    {
        Route(HttpRequest::Method::GET, path, std::move(handler));
    }

    void HttpServer::Post(const std::string& path, RouteHandler handler)
    {
        Route(HttpRequest::Method::POST, path, std::move(handler));
    }

    void HttpServer::SetCORSEnabled(bool enable)
    {
        m_CORSEnabled = enable;
    }

    bool HttpServer::Start(const std::string& bindAddr, uint16_t port)
    {
        if (m_Running.load()) return false;

        m_ListenSocket = std::make_shared<TCPSocket>();
        m_ListenSocket->SetReuseAddr(true);

        if (m_ListenSocket->Bind(bindAddr, port) != SocketResult::OK)
        {
            m_ListenSocket.reset();
            return false;
        }

        if (m_ListenSocket->Listen() != SocketResult::OK)
        {
            m_ListenSocket.reset();
            return false;
        }

        m_Port = port;
        m_Running.store(true);
        m_AcceptThread = std::thread(&HttpServer::AcceptLoop, this);
        return true;
    }

    void HttpServer::Stop()
    {
        m_Running.store(false);

        if (m_ListenSocket)
        {
            m_ListenSocket->Close();
        }

        if (m_AcceptThread.joinable())
        {
            m_AcceptThread.join();
        }

        // Join all client handler threads
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            for (auto& t : m_ClientThreads)
            {
                if (t.joinable()) t.join();
            }
            m_ClientThreads.clear();
        }

        m_ListenSocket.reset();
    }

    void HttpServer::AcceptLoop()
    {
        while (m_Running.load())
        {
            TCPSocket::Ptr client;
            SocketResult result = m_ListenSocket->Accept(client);

            if (result != SocketResult::OK)
            {
                if (!m_Running.load()) break; // Server shutting down
                continue;
            }

            // Track client threads for clean shutdown
            std::lock_guard<std::recursive_mutex> lock(m_Guard);

            // Clean up finished threads first
            m_ClientThreads.erase(
                std::remove_if(m_ClientThreads.begin(), m_ClientThreads.end(),
                    [](std::thread& t) {
                        if (t.joinable()) {
                            // Can't check if finished without joining, so skip
                            return false;
                        }
                        return true;
                    }),
                m_ClientThreads.end());

            m_ClientThreads.emplace_back([this, client = std::move(client)]() mutable {
                HandleClient(std::move(client));
            });
        }
    }

    void HttpServer::HandleClient(TCPSocket::Ptr client)
    {
        client->SetTimeout(RECV_TIMEOUT_SEC);
        client->SetNoDelay(true);

        // Read the full HTTP request
        std::string rawRequest;
        rawRequest.reserve(4096);

        char buf[4096];
        bool headersDone = false;
        size_t contentLength = 0;
        size_t bodyReceived = 0;

        while (rawRequest.size() < MAX_REQUEST_SIZE)
        {
            size_t received = 0;
            SocketResult result = client->Receive(buf, sizeof(buf), &received);

            if (result != SocketResult::OK || received == 0)
            {
                break;
            }

            rawRequest.append(buf, received);

            // Check if we've received all headers
            if (!headersDone)
            {
                size_t headerEnd = rawRequest.find("\r\n\r\n");
                if (headerEnd != std::string::npos)
                {
                    headersDone = true;

                    // Extract Content-Length
                    HttpRequest tempReq;
                    if (tempReq.Parse(rawRequest))
                    {
                        contentLength = tempReq.GetContentLength();
                    }

                    bodyReceived = rawRequest.size() - (headerEnd + 4);
                }
            }

            // Check if we've received the full body
            if (headersDone && bodyReceived >= contentLength)
            {
                break;
            }

            if (headersDone)
            {
                bodyReceived = rawRequest.size() - rawRequest.find("\r\n\r\n") - 4;
            }
        }

        // Parse and dispatch
        HttpRequest request;
        if (!request.Parse(rawRequest))
        {
            HttpResponse resp = HttpResponse::BadRequest("Malformed HTTP request");
            std::string serialized = resp.Serialize();
            client->SendAll(serialized.c_str(), serialized.size());
            return;
        }

        // Handle CORS preflight
        if (m_CORSEnabled && request.GetMethod() == HttpRequest::Method::OPTIONS)
        {
            HttpResponse resp = HttpResponse::NoContent();
            AddCORSHeaders(resp);
            std::string serialized = resp.Serialize();
            client->SendAll(serialized.c_str(), serialized.size());
            return;
        }

        HttpResponse response = DispatchRequest(request);

        if (m_CORSEnabled)
        {
            AddCORSHeaders(response);
        }

        std::string serialized = response.Serialize();
        client->SendAll(serialized.c_str(), serialized.size());
    }

    HttpResponse HttpServer::DispatchRequest(const HttpRequest& request)
    {
        RouteHandler handler;
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            RouteKey key{request.GetMethod(), request.GetPath()};
            auto it = m_Routes.find(key);
            if (it != m_Routes.end())
            {
                handler = it->second;
            }
        }

        if (!handler)
        {
            return HttpResponse::NotFound("Route not found: " + request.GetPath());
        }

        try
        {
            return handler(request);
        }
        catch (const std::exception& e)
        {
            return HttpResponse::InternalError(e.what());
        }
        catch (...)
        {
            return HttpResponse::InternalError("Unknown error");
        }
    }

    void HttpServer::AddCORSHeaders(HttpResponse& response) const
    {
        response.SetHeader("Access-Control-Allow-Origin", "*");
        response.SetHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
        response.SetHeader("Access-Control-Allow-Headers", "Content-Type, Authorization");
        response.SetHeader("Access-Control-Max-Age", "86400");
    }

} // namespace nsdk::net

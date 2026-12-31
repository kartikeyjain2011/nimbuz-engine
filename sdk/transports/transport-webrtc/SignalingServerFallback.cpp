#ifndef NSDK_USE_UWEBSOCKETS
/*
 * NimbusStream SDK -- Development/Testing WebSocket Signaling Server
 *
 * Built-in RFC 6455 implementation using select() for portability.
 * Limited to FD_SETSIZE (~1024 on Linux). For production, use uWebSockets.
 *
 * Signaling protocol (JSON over WebSocket) — Server-Offers pattern:
 *   Client -> Server:
 *     {"type":"ready","clientId":"browser_123"}   -- request server offer
 *     {"type":"answer","sdp":"..."}               -- client's answer to server offer
 *     {"type":"candidate","candidate":"...","sdpMid":"...","sdpMLineIndex":0}
 *
 *   Server -> Client:
 *     {"type":"offer","sdp":"..."}                -- server's offer (owns tracks)
 *     {"type":"candidate","candidate":"...","sdpMid":"...","sdpMLineIndex":0}
 *     {"type":"error","message":"..."}
 *
 *   The website's player opens with "hello" instead of "ready"; see WebAppProtocol.h.
 *
 *   Legacy client-offers flow (backward compat):
 *     Client sends {"type":"offer","sdp":"..."} -> Server responds {"type":"answer","sdp":"..."}
 *
 * Namespace: nsdk::transport_webrtc
 * MIT License -- Copyright (c) 2025 NimbusPlay
 */

#include "SignalingHandler.h"
#include "WebRTCServerTransportImpl.h"
#include "WebAppProtocol.h"
#include "../transport-nimbus/NLog.h"

// WebSocket handshake Sec-WebSocket-Accept = base64(SHA1(key + GUID)) (RFC 6455).
// Linux/macOS: OpenSSL SHA1. Windows: native CNG (bcrypt) — no OpenSSL link
// needed on the MSVC/GStreamer build. Both compute the identical SHA-1 digest.
#ifdef _WIN32
    #include <windows.h>
    #include <bcrypt.h>
    #pragma comment(lib, "bcrypt.lib")
    #ifndef SHA_DIGEST_LENGTH
    #define SHA_DIGEST_LENGTH 20
    #endif
#else
    #include <openssl/sha.h>
#endif

#include <sstream>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <cstdlib>
#include <cerrno>

#ifdef _WIN32
    #include <winsock2.h>
    #include <ws2tcpip.h>
    #include <basetsd.h>
    #pragma comment(lib, "ws2_32.lib")

    // POSIX ssize_t is not defined by MSVC; map it to the Win32 SSIZE_T so the
    // recv()/send() return-value handling below compiles identically on Windows.
    using ssize_t = SSIZE_T;

    using SocketFd = SOCKET;
    static constexpr SocketFd INVALID_SOCKET_FD = INVALID_SOCKET;
    static constexpr int SEND_FLAGS = 0;

    static inline void PlatformCloseSocket(SocketFd fd) { closesocket(fd); }
    static inline void PlatformShutdownSocket(SocketFd fd) { shutdown(fd, SD_BOTH); }
    static inline int  PlatformGetLastError() { return WSAGetLastError(); }
    static inline bool PlatformIsWouldBlock(int err) { return err == WSAEWOULDBLOCK; }
#else
    #include <sys/socket.h>
    #include <netinet/in.h>
    #include <netinet/tcp.h>
    #include <arpa/inet.h>
    #include <unistd.h>
    #include <fcntl.h>

    using SocketFd = int;
    static constexpr SocketFd INVALID_SOCKET_FD = -1;
    static constexpr int SEND_FLAGS = MSG_NOSIGNAL;

    static inline void PlatformCloseSocket(SocketFd fd) { ::close(fd); }
    static inline void PlatformShutdownSocket(SocketFd fd) { ::shutdown(fd, SHUT_RDWR); }
    static inline int  PlatformGetLastError() { return errno; }
    static inline bool PlatformIsWouldBlock(int err) { return err == EAGAIN || err == EWOULDBLOCK; }
#endif

namespace
{
    static constexpr const char* LOG_TAG = "SignalingFallback";
    static constexpr size_t MAX_RECV_BUFFER = 65536;
    static constexpr std::chrono::seconds UPGRADE_TIMEOUT{10};
    static constexpr std::chrono::seconds PING_INTERVAL{20};
    static constexpr std::chrono::seconds PONG_TIMEOUT{10};
    // RFC 6455 section 7.4.1. 1005 stands for "no code" and is never sent.
    static constexpr uint16_t WS_CLOSE_PROTOCOL_ERROR = 1002;
    static constexpr uint16_t WS_CLOSE_NO_STATUS = 1005;
    // 4000-4999 is the private-use range: this player connected elsewhere.
    static constexpr uint16_t WS_CLOSE_REPLACED = 4009;
    static constexpr const char* WS_MAGIC_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
}

namespace nsdk::transport_webrtc
{
    // =========================================================================
    // Constructor / Destructor
    // =========================================================================
    SignalingHandler::SignalingHandler(WebRTCServerTransportImpl* transport)
        : m_transport(transport)
    {
    }

    SignalingHandler::~SignalingHandler()
    {
        Stop();
    }

    // =========================================================================
    // Start
    // =========================================================================
    bool SignalingHandler::Start(uint16_t port, const std::string& path)
    {
        if (m_running.load()) return false;

        m_wsPath = path.empty() ? "/ws" : path;
        if (!OpenListener(port))
            return false;
        m_running.store(true);
        m_teardownRunning.store(true);
        m_teardownThread = std::thread([this]() { TeardownLoop(); });

        m_serverThread = std::thread([this]() { ServerLoop(); });

        NLog::Info(LOG_TAG, "Signaling server starting on port %d path=%s", port, path.c_str());
        return true;
    }

    // =========================================================================
    // Stop
    // =========================================================================
    void SignalingHandler::Stop()
    {
        m_running.store(false);
        if (!m_serverThread.joinable() && !m_teardownThread.joinable()) return;

        // Join first: the loop holds ClientConnection pointers across recv() and
        // owns m_serverFd. select() wakes every 100 ms to see m_running.
        if (m_serverThread.joinable())
            m_serverThread.join();

        CloseAllClients();

        // Drain and join the teardown worker so no session teardown outlives
        // this object (the worker holds a raw transport pointer).
        m_teardownRunning.store(false);
        m_teardownCv.notify_all();
        if (m_teardownThread.joinable())
            m_teardownThread.join();

        NLog::Info(LOG_TAG, "Signaling server stopped");
    }

    // =========================================================================
    // SetIceServers
    // =========================================================================
    void SignalingHandler::SetIceServers(const std::string& iceServersJson)
    {
        std::lock_guard<std::mutex> lock(m_iceServersMutex);
        m_iceServersJson = iceServersJson;
    }

    // =========================================================================
    // SetTicketAuth
    // =========================================================================
    void SignalingHandler::SetTicketAuth(const std::string& secret, const std::string& sessionId,
                                         const std::string& vm)
    {
        m_ticketVerifier.Configure(secret, sessionId, vm);
    }

    bool SignalingHandler::IsControlAuthorized(const std::string& request) const
    {
        if (m_controlToken.empty())
            return false; // mutating endpoints fail closed

        std::string provided = ExtractHeader(request, "Authorization");
        static constexpr const char* kBearer = "Bearer ";
        if (provided.rfind(kBearer, 0) == 0)
            provided.erase(0, std::strlen(kBearer));
        else
            provided = ExtractHeader(request, "X-Nimbus-Control-Token");

        // Constant-time comparison (including length) so the bearer token
        // cannot be recovered one byte at a time from response timing.
        const size_t maxLen = std::max(provided.size(), m_controlToken.size());
        unsigned char diff =
            static_cast<unsigned char>(provided.size() ^ m_controlToken.size());
        for (size_t i = 0; i < maxLen; ++i)
        {
            const unsigned char a =
                i < provided.size() ? static_cast<unsigned char>(provided[i]) : 0;
            const unsigned char b =
                i < m_controlToken.size() ? static_cast<unsigned char>(m_controlToken[i]) : 0;
            diff |= static_cast<unsigned char>(a ^ b);
        }
        return diff == 0;
    }

    // =========================================================================
    // OpenListener -- create, bind and listen; false if the port is unusable
    // =========================================================================
    bool SignalingHandler::OpenListener(uint16_t port)
    {
#ifdef _WIN32
        // Winsock MUST be initialized (WSAStartup) before any socket call on
        // Windows, or ::socket() fails with WSANOTINITIALISED (10093). The
        // WebRTC transport path does NOT go through the nimbus ServerTransport
        // (which calls WSAStartup) nor construct an nsdk::net::Socket (which
        // ref-counts WSAStartup via nsdk::net::Initializer) — the signaling
        // server uses raw winsock directly. Initialize it here via a
        // process-lifetime magic-static guard: WSAStartup runs exactly once
        // (thread-safe C++11 static init) and WSACleanup runs at process exit,
        // so repeated Start/Stop cycles are safe. Verified: Microsoft Winsock
        // docs — every winsock app must call WSAStartup before socket().
        static struct WsaGuard
        {
            WsaGuard()  { WSADATA d; ::WSAStartup(MAKEWORD(2, 2), &d); }
            ~WsaGuard() { ::WSACleanup(); }
        } s_wsaGuard;
#endif

        m_serverFd = ::socket(AF_INET, SOCK_STREAM, 0);
        if (m_serverFd == INVALID_SOCKET_FD)
        {
            NLog::Error(LOG_TAG, "Failed to create server socket: %d", PlatformGetLastError());
            return false;
        }

        int opt = 1;
#ifdef _WIN32
        // Winsock SO_REUSEADDR lets a second process bind the same live port.
        setsockopt(m_serverFd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                   reinterpret_cast<const char*>(&opt), sizeof(opt));
#else
        setsockopt(m_serverFd, SOL_SOCKET, SO_REUSEADDR,
                   reinterpret_cast<const char*>(&opt), sizeof(opt));
#endif

        struct sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = INADDR_ANY;
        addr.sin_port = htons(port);

        // An exclusive port stays taken until the previous process's connections
        // have ended (Microsoft Learn, "Using SO_REUSEADDR and
        // SO_EXCLUSIVEADDRUSE"), so a quick restart may have to wait for it.
        constexpr int kBindAttempts = 20; // x 500 ms
        bool bound = false;
        for (int attempt = 0; attempt < kBindAttempts && !bound; ++attempt)
        {
            if (attempt > 0)
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
            bound = ::bind(m_serverFd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0;
        }
        if (!bound)
        {
            NLog::Error(LOG_TAG, "Failed to bind port %d: %d", port, PlatformGetLastError());
            PlatformCloseSocket(m_serverFd);
            m_serverFd = INVALID_SOCKET_FD;
            return false;
        }

        if (::listen(m_serverFd, 16) < 0)
        {
            NLog::Error(LOG_TAG, "Failed to listen: %d", PlatformGetLastError());
            PlatformCloseSocket(m_serverFd);
            m_serverFd = INVALID_SOCKET_FD;
            return false;
        }

        NLog::Info(LOG_TAG, "Signaling server listening on port %d", port);
        return true;
    }

    // =========================================================================
    // ServerLoop -- main accept/select loop
    // =========================================================================
    void SignalingHandler::ServerLoop()
    {
        while (m_running.load())
        {
            // Connections that never upgrade, or whose peer vanished, must not
            // hold a select() slot. A session with live media is never pinged:
            // ICE consent already detects its loss, and a broken signaling path
            // alone must not end a stream that still works.
            std::vector<std::pair<int, uint16_t>> staleFds;
            std::vector<int> pingFds;
            {
                const auto now = std::chrono::steady_clock::now();
                std::lock_guard<std::recursive_mutex> lock(m_clientsMutex);
                for (auto& [fd, client] : m_clients)
                {
                    if (client.pendingClose != 0)
                    {
                        staleFds.emplace_back(fd, client.pendingClose);
                    }
                    else if (!client.wsUpgraded)
                    {
                        if (now - client.acceptedAt > UPGRADE_TIMEOUT)
                            staleFds.emplace_back(fd, uint16_t{0});
                    }
                    else if (client.session && client.session->IsConnected())
                    {
                        client.lastRecvAt = now;
                        client.pingPending = false;
                    }
                    else if (now - client.lastRecvAt > PING_INTERVAL + PONG_TIMEOUT)
                    {
                        staleFds.emplace_back(fd, uint16_t{0});
                    }
                    else if (!client.pingPending && now - client.lastRecvAt > PING_INTERVAL)
                    {
                        client.pingPending = true;
                        pingFds.push_back(fd);
                    }
                }
            }
            for (const auto& [fd, closeCode] : staleFds)
                RemoveClient(fd, closeCode);
            for (int fd : pingFds)
                SendWebSocketFrame(fd, WS_OP_PING, nullptr, 0);

            fd_set readFds;
            FD_ZERO(&readFds);
            FD_SET(m_serverFd, &readFds);

            int maxFd = static_cast<int>(m_serverFd);

            {
                std::lock_guard<std::recursive_mutex> lock(m_clientsMutex);
                for (auto& [fd, client] : m_clients)
                {
                    FD_SET(fd, &readFds);
                    if (fd > maxFd) maxFd = fd;
                }
            }

            struct timeval tv{};
            tv.tv_sec = 0;
            tv.tv_usec = 100000; // 100ms timeout

            int ready = ::select(maxFd + 1, &readFds, nullptr, nullptr, &tv);
            if (ready < 0)
            {
                if (PlatformGetLastError() == EINTR) continue;
                break;
            }
            if (ready == 0) continue;

            // Accept new connections
            if (FD_ISSET(m_serverFd, &readFds))
            {
                struct sockaddr_in clientAddr{};
                socklen_t clientLen = sizeof(clientAddr);
                SocketFd clientFd = ::accept(m_serverFd,
                    reinterpret_cast<struct sockaddr*>(&clientAddr), &clientLen);
                if (clientFd != INVALID_SOCKET_FD)
                {
                    // A socket beyond FD_SETSIZE would never be polled (Winsock)
                    // or would write past the fd_set (POSIX). The listener uses
                    // one slot.
                    size_t clientCount = 0;
                    {
                        std::lock_guard<std::recursive_mutex> lock(m_clientsMutex);
                        clientCount = m_clients.size();
                    }
                    bool pollable = clientCount + 1 < static_cast<size_t>(FD_SETSIZE);
#ifndef _WIN32
                    pollable = pollable && clientFd < FD_SETSIZE;
#endif
                    if (pollable)
                        AddClient(static_cast<int>(clientFd));
                    else
                        PlatformCloseSocket(clientFd);
                }
            }

            // Handle client data
            std::vector<int> clientFds;
            {
                std::lock_guard<std::recursive_mutex> lock(m_clientsMutex);
                for (auto& [fd, client] : m_clients)
                    clientFds.push_back(fd);
            }

            for (int fd : clientFds)
            {
                if (FD_ISSET(fd, &readFds))
                    HandleClientData(fd);
            }
        }

        if (m_serverFd != INVALID_SOCKET_FD)
        {
            PlatformCloseSocket(m_serverFd);
            m_serverFd = INVALID_SOCKET_FD;
        }
    }

    // =========================================================================
    // HandleClientData
    // =========================================================================
    void SignalingHandler::HandleClientData(int clientFd)
    {
        ClientConnection* client = GetClient(clientFd);
        if (!client) return;

        uint8_t buf[4096];
        ssize_t bytesRead = ::recv(clientFd, reinterpret_cast<char*>(buf), sizeof(buf), 0);

        if (bytesRead <= 0)
        {
            RemoveClient(clientFd);
            return;
        }

        // One maximum-size frame plus whatever arrived behind it.
        if (client->recvBuffer.size() + static_cast<size_t>(bytesRead) > 2 * MAX_RECV_BUFFER)
        {
            NLog::Warning(LOG_TAG, "Client %d exceeded the receive buffer limit", clientFd);
            RemoveClient(clientFd);
            return;
        }

        client->recvBuffer.insert(client->recvBuffer.end(), buf, buf + bytesRead);
        client->lastRecvAt = std::chrono::steady_clock::now();
        client->pingPending = false;

        if (!client->wsUpgraded)
        {
            // Look for end of HTTP headers
            std::string request(client->recvBuffer.begin(), client->recvBuffer.end());
            size_t headerEnd = request.find("\r\n\r\n");
            if (headerEnd != std::string::npos)
            {
                std::string httpRequest = request.substr(0, headerEnd + 4);

                // Check if it's a WebSocket upgrade or HTTP request
                // (header names and this value are case-insensitive).
                std::string upgrade = ExtractHeader(httpRequest, "Upgrade");
                std::transform(upgrade.begin(), upgrade.end(), upgrade.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (upgrade.find("websocket") != std::string::npos)
                {
                    if (PerformWebSocketHandshake(clientFd, httpRequest, m_wsPath))
                    {
                        client->wsUpgraded = true;
                        client->recvBuffer.erase(
                            client->recvBuffer.begin(),
                            client->recvBuffer.begin() + headerEnd + 4);
                    }
                    else
                    {
                        RemoveClient(clientFd);
                    }
                }
                else
                {
                    // Plain HTTP (NVCF REST). For POSTs (creds/endsession) the body
                    // may span multiple recv() calls, so wait until Content-Length
                    // bytes of body are buffered before dispatching. GETs have no
                    // body and dispatch immediately.
                    size_t contentLength = 0;
                    {
                        const std::string hdrLower = httpRequest; // headers only
                        size_t clPos = hdrLower.find("Content-Length:");
                        if (clPos == std::string::npos) clPos = hdrLower.find("content-length:");
                        if (clPos != std::string::npos)
                            contentLength = static_cast<size_t>(std::strtoul(hdrLower.c_str() + clPos + 15, nullptr, 10));
                    }

                    const size_t haveBody = request.size() - (headerEnd + 4);
                    if (contentLength > 0 && haveBody < contentLength)
                    {
                        // Body not fully received yet -- keep buffering.
                        return;
                    }

                    // Dispatch the full request (headers + complete body).
                    HandleHttpRequest(clientFd, request);
                    RemoveClient(clientFd);
                }
            }
            return;
        }

        // Parse WebSocket frames
        WsOpcode opcode;
        std::vector<uint8_t> payload;
        while (ParseWebSocketFrame(*client, opcode, payload))
        {
            switch (opcode)
            {
            case WS_OP_TEXT:
            {
                std::string message(payload.begin(), payload.end());
                HandleMessage(clientFd, message);
                break;
            }
            case WS_OP_BINARY:
            {
                if (client->session)
                    client->session->ProcessInputMessage(payload.data(), payload.size());
                break;
            }
            case WS_OP_PING:
                SendWebSocketFrame(clientFd, WS_OP_PONG, payload.data(), payload.size());
                break;
            case WS_OP_CLOSE:
            {
                // Answer with the peer's own status code (RFC 6455 section 5.5.1).
                uint16_t closeCode = WS_CLOSE_NO_STATUS;
                if (payload.size() == 1)
                    closeCode = WS_CLOSE_PROTOCOL_ERROR;
                else if (payload.size() >= 2)
                {
                    closeCode = static_cast<uint16_t>((payload[0] << 8) | payload[1]);
                    // Outside the ranges an endpoint may send (section 7.4).
                    if (closeCode < 1000 || closeCode > 4999 ||
                        (closeCode >= 1004 && closeCode <= 1006) || closeCode == 1015)
                        closeCode = WS_CLOSE_PROTOCOL_ERROR;
                }
                RemoveClient(clientFd, closeCode);
                return;
            }
            default:
                break;
            }
        }

        if (client->protocolError)
        {
            NLog::Warning(LOG_TAG, "Client %d sent an invalid WebSocket frame", clientFd);
            RemoveClient(clientFd, WS_CLOSE_PROTOCOL_ERROR);
        }
    }

    // A game that hides the cursor steers with mouse movement (cameras, aiming).
    static bool GameHidesCursor()
    {
#ifdef _WIN32
        CURSORINFO cursor{};
        cursor.cbSize = sizeof(cursor);
        return GetCursorInfo(&cursor) && cursor.flags == 0;
#else
        return false;
#endif
    }

    // =========================================================================
    // HandleMessage -- signaling protocol (server-offers pattern)
    //
    // Flow:
    //   1. Client connects WebSocket
    //   2. Client sends {"type":"ready"} to signal it's ready for an offer
    //   3. Server creates session, generates offer (libdatachannel creates it
    //      automatically when tracks are added), sends {"type":"offer","sdp":"..."}
    //   4. Client calls setRemoteDescription(offer), createAnswer(), sends
    //      {"type":"answer","sdp":"..."}
    //   5. Server calls setRemoteDescription(answer)
    //   6. ICE candidates exchanged bidirectionally
    //
    // This eliminates the m-line ordering bug: since the server owns the offer,
    // the client's answer always matches the server's m-line order.
    //
    // Also supports legacy client-offers flow for backward compatibility:
    //   Client sends {"type":"offer","sdp":"..."} → server responds with answer
    // =========================================================================
    void SignalingHandler::HandleMessage(int clientFd, const std::string& message)
    {
        ClientConnection* client = GetClient(clientFd);
        if (!client) return;

        std::string type = JsonExtractString(message, "type");

        if (type == "ready" || type == "join" || type == "hello")
        {
            // Client is ready to receive the server's offer.
            // Create session and send the server-generated offer.
            if (client->session)
            {
                NLog::Warning(LOG_TAG, "Client %d already has a session", clientFd);
                return;
            }

            client->webApp = type == "hello";
            WebRTCServerTransportImpl::ClientRequest request;
            request.limit = client->pass.limit;
            // The website starts games only; other pages say so themselves.
            request.game = client->webApp || client->pass.fromWebsite ||
                           message.find("\"game\":true") != std::string::npos;
            std::string clientId = JsonExtractString(message, "clientId");
            if (client->webApp)
            {
                // The session is the seat: the same player coming back takes it over.
                clientId = client->pass.sessionId.empty() ? webapp::JsonText(message, "session")
                                                          : client->pass.sessionId;
                request.start = webapp::ParsePicture(webapp::JsonText(message, "resolution"),
                                                     webapp::JsonNumber(message, "fps").value_or(0.0));
                if (request.start.width == 0) request.start = request.limit;
            }
            if (clientId.empty())
                clientId = "client_" + std::to_string(clientFd);

            bool busy = false;
            request.clientID = clientId;
            request.authorized = client->authorized;
            request.hdr10 = JsonExtractString(message, "dynamicRange") == "hdr10";
            client->session = m_transport->CreateSession(request, &busy);
            if (!client->session)
            {
                SendRefusal(clientFd, busy);
                return;
            }

            // Set ICE candidate callback to send candidates back to client
            client->session->SetIceCandidateCallback(
                [this, clientFd, webApp = client->webApp, handle = client->session->GetHandle()](
                                 const std::string& candidate,
                                 const std::string& sdpMid, int sdpMLineIndex) {
                    if (webApp)
                    {
                        if (!candidate.empty())
                            SendCandidate(clientFd, handle,
                                "{\"type\":\"candidate\",\"candidate\":{\"candidate\":\"" + JsonEscapeString(candidate)
                                + "\",\"sdpMid\":null,\"sdpMLineIndex\":" + std::to_string(sdpMLineIndex) + "}}");
                        return;
                    }
                    std::string msg = "{\"type\":\"candidate\",\"candidate\":"
                        + (candidate.empty()
                            ? std::string("null")
                            : std::string("\"") + JsonEscapeString(candidate) + "\"")
                        + ",\"sdpMid\":\"" + JsonEscapeString(sdpMid)
                        + "\",\"sdpMLineIndex\":" + std::to_string(sdpMLineIndex) + "}";
                    SendCandidate(clientFd, handle, msg);
                });

            // libdatachannel generates the offer automatically when tracks/channels
            // are added. Retrieve it via GetLocalOffer().
            std::string offerSdp = client->session->GetLocalOffer();
            if (!offerSdp.empty())
            {
                std::string response = "{\"type\":\"offer\",\"sdp\":\""
                    + JsonEscapeString(offerSdp) + "\",\"dynamicRange\":\""
                    + (client->session->IsHdr10() ? "hdr10" : "sdr") + "\"}";
                SendToClient(clientFd, response);
                ReleaseCandidates(clientFd, client->session->GetHandle());
                NLog::Info(LOG_TAG, "Sent server offer to client %d (%zu bytes)",
                           clientFd, offerSdp.size());
            }
            else
            {
                NLog::Error(LOG_TAG, "Failed to generate server offer for client %d", clientFd);
                std::string err = "{\"type\":\"error\",\"message\":\"offer generation failed\"}";
                SendToClient(clientFd, err);
                {
                    std::lock_guard<std::recursive_mutex> lock(m_clientsMutex);
                    client->earlyCandidates.clear();
                }
                // Release the seat so the client can send "ready" again.
                WebRTCServerSessionImpl::Ptr failed;
                failed.swap(client->session);
                RequestTeardown(std::move(failed));
            }
        }
        else if (type == "answer")
        {
            // Client's answer to our server offer
            std::string sdp = JsonExtractString(message, "sdp");
            if (sdp.empty())
            {
                NLog::Warning(LOG_TAG, "Received answer with empty SDP");
                return;
            }

            if (!client->session)
            {
                NLog::Warning(LOG_TAG, "Received answer but no session for client %d", clientFd);
                return;
            }

            if (client->session->SetRemoteDescription("answer", sdp))
            {
                NLog::Info(LOG_TAG, "Client %d answer set successfully", clientFd);
            }
            else
            {
                NLog::Error(LOG_TAG, "Failed to set client %d answer", clientFd);
            }
        }
        else if (type == "offer")
        {
            // Legacy: client-offers flow (backward compatibility)
            std::string sdp = JsonExtractString(message, "sdp");
            if (sdp.empty())
            {
                NLog::Warning(LOG_TAG, "Received offer with empty SDP");
                return;
            }

            // Create session if not exists
            if (!client->session)
            {
                std::string clientId = "client_" + std::to_string(clientFd);
                bool busy = false;
                WebRTCServerTransportImpl::ClientRequest request;
                request.clientID = clientId;
                request.authorized = client->authorized;
                request.limit = client->pass.limit;
                client->session = m_transport->CreateSession(request, &busy);
                if (!client->session)
                {
                    SendRefusal(clientFd, busy);
                    return;
                }

                // Set ICE candidate callback to send candidates back to client
                client->session->SetIceCandidateCallback(
                    [this, clientFd, handle = client->session->GetHandle()](
                                     const std::string& candidate,
                                     const std::string& sdpMid, int sdpMLineIndex) {
                        std::string msg = "{\"type\":\"candidate\",\"candidate\":"
                            + (candidate.empty()
                                ? std::string("null")
                                : std::string("\"") + JsonEscapeString(candidate) + "\"")
                            + ",\"sdpMid\":\"" + JsonEscapeString(sdpMid)
                            + "\",\"sdpMLineIndex\":" + std::to_string(sdpMLineIndex) + "}";
                        SendToSession(clientFd, handle, msg);
                    });
            }

            // Set remote description (the offer)
            if (client->session->SetRemoteDescription("offer", sdp))
            {
                // Get the answer (libdatachannel generates it automatically)
                std::string answer = client->session->CreateAnswer();
                if (!answer.empty())
                {
                    std::string response = "{\"type\":\"answer\",\"sdp\":\""
                        + JsonEscapeString(answer) + "\"}";
                    SendToClient(clientFd, response);
                }
            }
        }
        else if (type == "candidate")
        {
            if (!client->session) return;

            // Finds the text whether the candidate is flat or inside an object.
            std::string candidate = webapp::JsonText(message, "candidate");
            std::string sdpMid = webapp::JsonText(message, "sdpMid");
            int sdpMLineIndex = JsonExtractInt(message, "sdpMLineIndex", 0);

            client->session->AddIceCandidate(candidate, sdpMid, sdpMLineIndex);
        }
        else if (type == "input")
        {
            if (!client->session) return;
            const std::vector<uint8_t> input = webapp::EncodeInput(message, GameHidesCursor());
            if (!input.empty()) client->session->ProcessInputMessage(input.data(), input.size());
        }
    }

    // =========================================================================
    // HandleHttpRequest -- NVCF session REST API (streaming-functions.html 1:1)
    //   GET  /v1/streaming/ready      -- streaming readiness (media pipeline up)
    //   GET  /v1/streaming/startup    -- container startup probe
    //   POST /v1/streaming/creds      -- inject STUN/TURN access details + creds
    //   POST /v1/streaming/endsession -- end-of-session lifecycle hook
    // =========================================================================
    void SignalingHandler::HandleHttpRequest(int clientFd, const std::string& request)
    {
        std::string response;

        // Extract the request body (everything after the blank header line). NVCF
        // creds/endsession are POSTs carrying a small JSON object.
        std::string body;
        {
            const size_t hdrEnd = request.find("\r\n\r\n");
            if (hdrEnd != std::string::npos)
                body = request.substr(hdrEnd + 4);
        }

        auto jsonResponse = [](const char* status, const std::string& jsonBody) {
            return "HTTP/1.1 " + std::string(status)
                + "\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                + std::to_string(jsonBody.size()) + "\r\n\r\n" + jsonBody;
        };

        // Prometheus text exposition format (version 0.0.4). Served as
        // text/plain so a Prometheus scraper ingests it directly.
        auto textResponse = [](const char* status, const std::string& textBody) {
            return "HTTP/1.1 " + std::string(status)
                + "\r\nContent-Type: text/plain; version=0.0.4; charset=utf-8"
                + "\r\nConnection: close"
                + "\r\nContent-Length: " + std::to_string(textBody.size())
                + "\r\n\r\n" + textBody;
        };

        // Route on the request line only; headers and body are client-controlled.
        const std::string requestLine = request.substr(0, request.find("\r\n"));
        auto isRoute = [&requestLine](const char* route) {
            const size_t len = std::strlen(route);
            return requestLine.compare(0, len, route) == 0 &&
                   (requestLine.size() == len || requestLine[len] == ' ' ||
                    requestLine[len] == '?');
        };

        if (isRoute("GET /metrics"))
        {
            // VIOS-derived QoS metrics (enable_prometheus / prometheus_port).
            // The exporter renders ABR telemetry on its sampling cadence; here
            // we just serve the latest cached text.
            const std::string metrics = m_transport->GetPrometheusMetrics();
            response = textResponse("200 OK", metrics);
        }
        else if (isRoute("GET /v1/streaming/ready"))
        {
            bool ready = m_transport->IsReady();
            std::string b = ready ? "{\"ready\":true}" : "{\"ready\":false}";
            response = jsonResponse(ready ? "200 OK" : "503 Service Unavailable", b);
        }
        else if (isRoute("GET /v1/streaming/startup"))
        {
            response = jsonResponse("200 OK", "{\"status\":\"ok\"}");
        }
        else if (isRoute("POST /v1/streaming/creds"))
        {
            if (!IsControlAuthorized(request))
            {
                NLog::Warning(LOG_TAG, "Rejected unauthorized /v1/streaming/creds request");
                response = jsonResponse("401 Unauthorized", "{\"error\":\"unauthorized\"}");
            }
            else
            {
            // NVCF creds contract. We accept both the canonical NVCF STUN form
            // ({stunIp, stunPort, username, password}) and a richer form that also
            // carries an explicit TURN URL + ICE transport policy, so the same
            // endpoint serves direct-STUN and relay-only (hide-IP) deployments.
            //   { "stunUrl"|"stunIp"+"stunPort", "turnUrl",
            //     "username"|"turnUsername", "password"|"turnCredential",
            //     "iceTransportPolicy": "all"|"relay"|"nohost" }
            std::string stunUrl  = JsonExtractString(body, "stunUrl");
            if (stunUrl.empty())
            {
                const std::string stunIp = JsonExtractString(body, "stunIp");
                if (!stunIp.empty())
                {
                    const int stunPort = JsonExtractInt(body, "stunPort", 3478);
                    stunUrl = "stun:" + stunIp + ":" + std::to_string(stunPort);
                }
            }
            std::string turnUrl  = JsonExtractString(body, "turnUrl");
            std::string username = JsonExtractString(body, "turnUsername");
            if (username.empty()) username = JsonExtractString(body, "username");
            std::string password = JsonExtractString(body, "turnCredential");
            if (password.empty()) password = JsonExtractString(body, "password");
            std::string policy   = JsonExtractString(body, "iceTransportPolicy");

            const bool ok = m_transport->ApplyStreamingCreds(stunUrl, turnUrl, username, password, policy);
            response = jsonResponse(ok ? "200 OK" : "503 Service Unavailable",
                                    ok ? "{\"status\":\"ok\"}" : "{\"error\":\"transport not running\"}");
            }
        }
        else if (isRoute("POST /v1/streaming/endsession"))
        {
            if (!IsControlAuthorized(request))
            {
                NLog::Warning(LOG_TAG, "Rejected unauthorized /v1/streaming/endsession request");
                response = jsonResponse("401 Unauthorized", "{\"error\":\"unauthorized\"}");
            }
            else
            {
                m_transport->EndStreamingSession();
                // Save synchronization is launcher/provider-specific and is not
                // implemented by the transport itself. Report that explicitly;
                // the control plane must never infer success from stream drain.
                response = jsonResponse(
                    "200 OK",
                    "{\"status\":\"ended\",\"saveSyncStatus\":\"UNSUPPORTED\"}");
            }
        }
        else
        {
            response = jsonResponse("404 Not Found", "{\"error\":\"not found\"}");
        }

        ::send(clientFd, response.c_str(), response.size(), SEND_FLAGS);
    }

    // =========================================================================
    // WebSocket handshake (RFC 6455 section 4.2.2)
    // =========================================================================
    bool SignalingHandler::PerformWebSocketHandshake(
        int clientFd, const std::string& request, const std::string& expectedPath)
    {
        // Enforce the configured path. Accepting an upgrade on ANY path made
        // --signaling-path meaningless and let a probe land on the signaling
        // endpoint through an unintended route.
        const std::string path = StreamTicketVerifier::ExtractPathFromRequest(request);
        if (!expectedPath.empty() && path != expectedPath)
        {
            NLog::Warning(LOG_TAG, "Rejected upgrade on unexpected path '%s' (expected '%s')",
                          path.c_str(), expectedPath.c_str());
            const std::string deny = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n";
            ::send(clientFd, deny.c_str(), deny.size(), SEND_FLAGS);
            return false;
        }

        // The rest of the opening handshake (RFC 6455 section 4.2.1): GET over
        // HTTP/1.1 or later, Host, "Upgrade" among the Connection tokens, a
        // 16-byte key, and version 13.
        const std::string requestLine = request.substr(0, request.find("\r\n"));
        const size_t httpVersion = requestLine.rfind(" HTTP/");
        std::string connection = "," + ExtractHeader(request, "Connection") + ",";
        connection.erase(std::remove_if(connection.begin(), connection.end(),
                                        [](char c) { return c == ' ' || c == '\t'; }),
                         connection.end());
        std::transform(connection.begin(), connection.end(), connection.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        const std::string key = ExtractHeader(request, "Sec-WebSocket-Key");
        // 16 bytes are 22 base64 characters plus "==".
        const bool keyValid = key.size() == 24 && key.compare(22, 2, "==") == 0 &&
            std::all_of(key.begin(), key.begin() + 22, [](unsigned char c) {
                return std::isalnum(c) || c == '+' || c == '/';
            });

        std::string reject;
        if (requestLine.compare(0, 4, "GET ") != 0 || httpVersion == std::string::npos ||
            std::strtod(requestLine.c_str() + httpVersion + 6, nullptr) < 1.1 ||
            ExtractHeader(request, "Host").empty() ||
            connection.find(",upgrade,") == std::string::npos || !keyValid)
            reject = "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\n\r\n";
        else if (ExtractHeader(request, "Sec-WebSocket-Version") != "13")
            reject = "HTTP/1.1 426 Upgrade Required\r\nSec-WebSocket-Version: 13\r\n"
                     "Content-Length: 0\r\n\r\n";
        if (!reject.empty())
        {
            NLog::Warning(LOG_TAG, "Rejected malformed WebSocket handshake from client %d", clientFd);
            ::send(clientFd, reject.c_str(), static_cast<int>(reject.size()), SEND_FLAGS);
            return false;
        }

        // Per-session authorization. The control plane mints a ticket bound to
        // one session id with a short expiry; without this check the ticket was
        // decorative and any reachable client could negotiate a stream.
        StreamPass pass;
        const TicketResult ticket =
            m_ticketVerifier.Verify(StreamTicketVerifier::ExtractTokenFromRequest(request), pass);

        if (ticket != TicketResult::Valid && ticket != TicketResult::Disabled)
        {
            NLog::Warning(LOG_TAG, "Rejected signaling upgrade: ticket %s",
                          TicketResultToString(ticket));
            const std::string deny = "HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\n\r\n";
            ::send(clientFd, deny.c_str(), deny.size(), SEND_FLAGS);
            return false;
        }

        if (ClientConnection* client = GetClient(clientFd))
        {
            client->authorized = ticket == TicketResult::Valid;
            client->pass = std::move(pass);
        }

        std::string accept = ComputeWebSocketAccept(key);

        std::string response =
            "HTTP/1.1 101 Switching Protocols\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            "Sec-WebSocket-Accept: " + accept + "\r\n\r\n";

        ssize_t sent = ::send(clientFd, response.c_str(), response.size(), SEND_FLAGS);
        return (sent == static_cast<ssize_t>(response.size()));
    }

    // =========================================================================
    // WebSocket frame parsing (RFC 6455 section 5.2)
    // =========================================================================
    bool SignalingHandler::ParseWebSocketFrame(
        ClientConnection& client, WsOpcode& opcode, std::vector<uint8_t>& payload)
    {
        auto& buf = client.recvBuffer;
        if (buf.size() < 2) return false;

        bool fin = (buf[0] & 0x80) != 0;
        opcode = static_cast<WsOpcode>(buf[0] & 0x0F);
        bool masked = (buf[1] & 0x80) != 0;
        uint64_t payloadLen = buf[1] & 0x7F;

        size_t headerSize = 2;
        if (payloadLen == 126)
        {
            if (buf.size() < 4) return false;
            payloadLen = (static_cast<uint64_t>(buf[2]) << 8) | buf[3];
            headerSize = 4;
        }
        else if (payloadLen == 127)
        {
            if (buf.size() < 10) return false;
            payloadLen = 0;
            for (int i = 0; i < 8; ++i)
                payloadLen = (payloadLen << 8) | buf[2 + i];
            headerSize = 10;
        }

        // Bound the frame and the reassembled message before any arithmetic or
        // allocation uses the length (RFC 6455 section 10.4), and fail the
        // connection on what the RFC forbids: unmasked client frames (5.1),
        // reserved bits and opcodes (5.2), a message started inside another one
        // or continued without a start (5.4), fragmented or oversized control
        // frames (5.5).
        const bool isControl = (opcode & 0x08) != 0;
        const bool isKnown = isControl ? opcode <= WS_OP_PONG : opcode <= WS_OP_BINARY;
        const bool inSequence =
            isControl || (opcode == WS_OP_CONTINUATION) == client.inFragmentedMessage;
        if (!masked || (buf[0] & 0x70) != 0 || !isKnown || !inSequence ||
            (isControl && (!fin || payloadLen > 125)) ||
            payloadLen > MAX_RECV_BUFFER ||
            client.framePayload.size() + payloadLen > MAX_RECV_BUFFER)
        {
            client.protocolError = true;
            return false;
        }

        size_t maskSize = masked ? 4 : 0;
        size_t totalFrameSize = headerSize + maskSize + static_cast<size_t>(payloadLen);

        if (buf.size() < totalFrameSize) return false;

        // Extract mask key
        uint8_t maskKey[4] = {0, 0, 0, 0};
        if (masked)
        {
            std::memcpy(maskKey, buf.data() + headerSize, 4);
        }

        // Extract and unmask payload
        payload.resize(static_cast<size_t>(payloadLen));
        const uint8_t* payloadStart = buf.data() + headerSize + maskSize;
        for (size_t i = 0; i < payloadLen; ++i)
        {
            payload[i] = payloadStart[i] ^ maskKey[i % 4];
        }

        // Handle fragmentation. A stored fragment reports WS_OP_CONTINUATION,
        // which the caller ignores, so frames already buffered behind it are
        // still parsed.
        if (opcode == WS_OP_CONTINUATION)
        {
            client.framePayload.insert(client.framePayload.end(),
                                       payload.begin(), payload.end());
            if (fin)
            {
                payload = std::move(client.framePayload);
                client.framePayload.clear();
                client.inFragmentedMessage = false;
                opcode = client.fragmentOpcode;
            }
            else
            {
                buf.erase(buf.begin(), buf.begin() + totalFrameSize);
                return true; // Need more fragments
            }
        }
        else if (!fin)
        {
            client.fragmentOpcode = opcode;
            client.framePayload = std::move(payload);
            client.inFragmentedMessage = true;
            opcode = WS_OP_CONTINUATION;
            buf.erase(buf.begin(), buf.begin() + totalFrameSize);
            return true; // Need more fragments
        }

        buf.erase(buf.begin(), buf.begin() + totalFrameSize);
        return true;
    }

    // =========================================================================
    // SendWebSocketFrame
    // =========================================================================
    bool SignalingHandler::SendWebSocketFrame(
        int clientFd, WsOpcode opcode, const uint8_t* payload, size_t payloadLen)
    {
        std::lock_guard<std::mutex> sendLock(m_sendMutex);
        return SendFrameLocked(clientFd, opcode, payload, payloadLen);
    }

    bool SignalingHandler::SendFrameLocked(
        int clientFd, WsOpcode opcode, const uint8_t* payload, size_t payloadLen)
    {
        std::vector<uint8_t> frame;
        frame.push_back(0x80 | static_cast<uint8_t>(opcode)); // FIN + opcode

        if (payloadLen < 126)
        {
            frame.push_back(static_cast<uint8_t>(payloadLen));
        }
        else if (payloadLen <= 65535)
        {
            frame.push_back(126);
            frame.push_back(static_cast<uint8_t>((payloadLen >> 8) & 0xFF));
            frame.push_back(static_cast<uint8_t>(payloadLen & 0xFF));
        }
        else
        {
            frame.push_back(127);
            for (int i = 7; i >= 0; --i)
                frame.push_back(static_cast<uint8_t>((payloadLen >> (i * 8)) & 0xFF));
        }

        if (payload && payloadLen > 0)
            frame.insert(frame.end(), payload, payload + payloadLen);

        size_t offset = 0;
        while (offset < frame.size())
        {
            const ssize_t sent = ::send(static_cast<SocketFd>(clientFd),
                                        reinterpret_cast<const char*>(frame.data()) + offset,
                                        static_cast<int>(frame.size() - offset), SEND_FLAGS);
            if (sent <= 0)
            {
                // A partial frame desynchronizes the stream. Shut the socket
                // down so ServerLoop reaps the client.
                PlatformShutdownSocket(static_cast<SocketFd>(clientFd));
                return false;
            }
            offset += static_cast<size_t>(sent);
        }
        return true;
    }

    // =========================================================================
    // SendToClient
    // =========================================================================
    void SignalingHandler::SendToClient(int clientFd, const std::string& message)
    {
        SendWebSocketFrame(clientFd, WS_OP_TEXT,
                           reinterpret_cast<const uint8_t*>(message.data()),
                           message.size());
    }

    void SignalingHandler::SendRefusal(int clientFd, bool busy)
    {
        SendToClient(clientFd, busy
            ? "{\"type\":\"error\",\"code\":\"SESSION_BUSY\",\"retryAfterMs\":5000,"
              "\"message\":\"another player is connected to this session\"}"
            : "{\"type\":\"error\",\"code\":\"SESSION_REFUSED\",\"message\":\"session refused\"}");
    }

    void SignalingHandler::SendCandidate(int clientFd, SessionHandle handle, const std::string& message)
    {
        {
            std::lock_guard<std::recursive_mutex> lock(m_clientsMutex);
            const auto it = m_clients.find(clientFd);
            if (it == m_clients.end()) return;
            if (!it->second.offerSent)
            {
                it->second.earlyCandidates.push_back(message);
                return;
            }
        }
        SendToSession(clientFd, handle, message);
    }

    void SignalingHandler::ReleaseCandidates(int clientFd, SessionHandle handle)
    {
        std::vector<std::string> early;
        {
            std::lock_guard<std::recursive_mutex> lock(m_clientsMutex);
            const auto it = m_clients.find(clientFd);
            if (it == m_clients.end()) return;
            it->second.offerSent = true;
            early.swap(it->second.earlyCandidates);
        }
        for (const std::string& message : early) SendToSession(clientFd, handle, message);
    }

    void SignalingHandler::NotifyReplaced(SessionHandle handle)
    {
        int fd = -1;
        {
            std::lock_guard<std::recursive_mutex> lock(m_clientsMutex);
            for (auto& [clientFd, client] : m_clients)
            {
                if (client.session && client.session->GetHandle() == handle)
                {
                    client.pendingClose = WS_CLOSE_REPLACED;
                    fd = clientFd;
                    break;
                }
            }
        }
        if (fd >= 0)
            SendToSession(fd, handle,
                          "{\"type\":\"session-ended\",\"reason\":\"replaced\"}");
    }

    void SignalingHandler::SendToSession(
        int clientFd, SessionHandle handle, const std::string& message)
    {
        std::lock_guard<std::mutex> sendLock(m_sendMutex);
        {
            std::lock_guard<std::recursive_mutex> lock(m_clientsMutex);
            auto it = m_clients.find(clientFd);
            if (it == m_clients.end() || !it->second.session ||
                it->second.session->GetHandle() != handle)
                return;
        }
        SendFrameLocked(clientFd, WS_OP_TEXT,
                        reinterpret_cast<const uint8_t*>(message.data()),
                        message.size());
    }

    // =========================================================================
    // Client management
    // =========================================================================
    void SignalingHandler::AddClient(int fd)
    {
        // Bound every blocking ::send() on this client socket with a send
        // timeout (SO_SNDTIMEO). ServerLoop is single-threaded: accept(),
        // recv(), and the WebSocket SendToClient()/SendWebSocketFrame() ::send()
        // calls all run on it, and SendToClient is ALSO invoked from the
        // GStreamer ICE-candidate callback thread. Without a timeout, a blocking
        // ::send() to a half-dead browser peer (TCP window full, peer gone but
        // no RST yet) blocks indefinitely, wedging the accept loop so a client
        // that reconnects right after a drop hangs at "connecting" — the exact
        // "not accepting after disconnect" symptom. With SO_SNDTIMEO the send
        // fails (EWOULDBLOCK/WSAEWOULDBLOCK) within a couple seconds, the frame
        // is dropped, and the loop stays responsive. Verified: POSIX uses
        // struct timeval, Winsock uses a DWORD milliseconds value (MS Learn
        // setsockopt SO_SNDTIMEO).
#ifdef _WIN32
        DWORD sndTimeoutMs = 2000;
        ::setsockopt(static_cast<SocketFd>(fd), SOL_SOCKET, SO_SNDTIMEO,
                     reinterpret_cast<const char*>(&sndTimeoutMs), sizeof(sndTimeoutMs));
#else
        struct timeval sndTimeout{};
        sndTimeout.tv_sec = 2;
        sndTimeout.tv_usec = 0;
        ::setsockopt(static_cast<SocketFd>(fd), SOL_SOCKET, SO_SNDTIMEO,
                     reinterpret_cast<const char*>(&sndTimeout), sizeof(sndTimeout));
#endif

        std::lock_guard<std::recursive_mutex> lock(m_clientsMutex);
        ClientConnection conn;
        conn.fd = static_cast<PlatformSocket>(fd);
        m_clients[fd] = std::move(conn);
    }

    void SignalingHandler::RemoveClient(int fd, uint16_t closeCode)
    {
        // Move the heavy WebRTC session teardown off the signaling thread.
        //
        // ROOT CAUSE OF "won't reconnect after disconnect": RemoveClient runs on
        // the SINGLE signaling accept/select thread (ServerLoop). Calling
        // DestroySession()->session->Close() inline tears down the GStreamer
        // webrtcbin pipeline (set_state(NULL) + unref + libnice ICE shutdown),
        // which can block this thread for seconds. While it blocks, select()/
        // accept() cannot run, so a client that reconnects immediately after
        // disconnecting hangs at "connecting" — the server is alive (pid up,
        // listening) but never accepts the new socket. Verified on the live VM:
        // the old pid was still running but stopped accepting after a disconnect.
        //
        // Fix: pull the session out under the lock, close the socket + erase the
        // client entry synchronously (fast), then hand the session to the
        // teardown worker so the accept loop stays responsive. The worker is
        // joined by Stop(), so shutdown never races an in-flight teardown.
        WebRTCServerSessionImpl::Ptr sessionToDestroy;
        {
            std::lock_guard<std::mutex> sendLock(m_sendMutex);
            if (closeCode != 0)
            {
                // Same lock as the close below, so nothing follows the Close frame.
                const uint8_t body[2] = { static_cast<uint8_t>(closeCode >> 8),
                                          static_cast<uint8_t>(closeCode & 0xFF) };
                SendFrameLocked(fd, WS_OP_CLOSE, body,
                                closeCode == WS_CLOSE_NO_STATUS ? 0 : sizeof(body));
            }
            std::lock_guard<std::recursive_mutex> lock(m_clientsMutex);
            auto it = m_clients.find(fd);
            if (it == m_clients.end()) return;
            sessionToDestroy = it->second.session;
            PlatformCloseSocket(static_cast<SocketFd>(fd));
            m_clients.erase(it);
        }

        if (sessionToDestroy)
            RequestTeardown(std::move(sessionToDestroy));
    }

    void SignalingHandler::RequestTeardown(WebRTCServerSessionImpl::Ptr session)
    {
        EnqueueTeardown(std::move(session));
    }

    // =========================================================================
    // Teardown worker
    // =========================================================================
    void SignalingHandler::EnqueueTeardown(WebRTCServerSessionImpl::Ptr session)
    {
        if (!session) return;

        // Free the single seat before the worker reaches DestroySession->Close().
        // Otherwise a player who reconnects during the multi-second GStreamer
        // teardown is answered with "session refused".
        if (m_transport)
            m_transport->ReleaseSessionSeat(session->GetHandle());

        {
            std::lock_guard<std::mutex> lock(m_teardownMutex);
            m_teardownQueue.push_back(std::move(session));
        }
        m_teardownCv.notify_one();
    }

    void SignalingHandler::TeardownLoop()
    {
        for (;;)
        {
            std::vector<WebRTCServerSessionImpl::Ptr> batch;
            {
                std::unique_lock<std::mutex> lock(m_teardownMutex);
                m_teardownCv.wait(lock, [this] {
                    return !m_teardownQueue.empty() || !m_teardownRunning.load();
                });

                // Drain whatever is queued even when stopping, so no session is
                // left with a live pipeline at process exit.
                batch.swap(m_teardownQueue);
                if (batch.empty() && !m_teardownRunning.load())
                    return;
            }

            for (auto& session : batch)
            {
                if (m_transport && session)
                    m_transport->DestroySession(session);
            }
        }
    }

    SignalingHandler::ClientConnection* SignalingHandler::GetClient(int fd)
    {
        std::lock_guard<std::recursive_mutex> lock(m_clientsMutex);
        auto it = m_clients.find(fd);
        if (it != m_clients.end())
            return &it->second;
        return nullptr;
    }

    void SignalingHandler::CloseAllClients()
    {
        std::map<int, ClientConnection> clients;
        {
            std::lock_guard<std::mutex> sendLock(m_sendMutex);
            std::lock_guard<std::recursive_mutex> lock(m_clientsMutex);
            clients.swap(m_clients);
            for (auto& entry : clients)
                PlatformCloseSocket(static_cast<SocketFd>(entry.first));
        }

        // Close() waits for GStreamer threads that may be inside SendToSession,
        // so it must not run under either lock.
        for (auto& entry : clients)
            EnqueueTeardown(std::move(entry.second.session));
    }

    // =========================================================================
    // Utility functions
    // =========================================================================
    std::string SignalingHandler::ExtractHeader(
        const std::string& request, const std::string& headerName)
    {
        // Match whole field names, line by line, and stop at the blank line: a
        // substring search also hit "X-Forwarded-Host" and the request body.
        const auto sameChar = [](unsigned char a, unsigned char b) {
            return std::tolower(a) == std::tolower(b);
        };
        size_t lineEnd = request.find("\r\n");
        while (lineEnd != std::string::npos)
        {
            const size_t start = lineEnd + 2;
            lineEnd = request.find("\r\n", start);
            const size_t end = (lineEnd == std::string::npos) ? request.size() : lineEnd;
            if (end == start) break;

            const size_t colon = start + headerName.size();
            if (colon >= end || request[colon] != ':' ||
                !std::equal(headerName.begin(), headerName.end(),
                            request.begin() + static_cast<std::ptrdiff_t>(start), sameChar))
                continue;

            const size_t first = request.find_first_not_of(" \t", colon + 1);
            if (first == std::string::npos || first >= end) return "";
            const size_t last = request.find_last_not_of(" \t", end - 1);
            return request.substr(first, last - first + 1);
        }
        return "";
    }

    std::string SignalingHandler::ComputeWebSocketAccept(const std::string& clientKey)
    {
        std::string combined = clientKey + WS_MAGIC_GUID;
        unsigned char hash[SHA_DIGEST_LENGTH];
#ifdef _WIN32
        // Native Windows CNG one-shot hash (verified against MS Learn
        // BCryptHash / BCRYPT_SHA1_ALG_HANDLE docs). BCRYPT_SHA1_ALG_HANDLE is
        // a pseudo-handle (no BCryptOpenAlgorithmProvider/Close needed).
        NTSTATUS st = BCryptHash(
            BCRYPT_SHA1_ALG_HANDLE, nullptr, 0,
            reinterpret_cast<PUCHAR>(const_cast<char*>(combined.c_str())),
            static_cast<ULONG>(combined.size()),
            hash, SHA_DIGEST_LENGTH);
        if (st != 0)  // STATUS_SUCCESS == 0
        {
            NLog::Error(LOG_TAG, "BCryptHash(SHA1) failed: 0x%08lx", (unsigned long)st);
            return std::string();
        }
#else
        SHA1(reinterpret_cast<const unsigned char*>(combined.c_str()),
             combined.size(), hash);
#endif
        return Base64Encode(hash, SHA_DIGEST_LENGTH);
    }

    std::string SignalingHandler::Base64Encode(const unsigned char* data, size_t length)
    {
        static const char table[] =
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string result;
        result.reserve(((length + 2) / 3) * 4);

        for (size_t i = 0; i < length; i += 3)
        {
            uint32_t n = static_cast<uint32_t>(data[i]) << 16;
            if (i + 1 < length) n |= static_cast<uint32_t>(data[i + 1]) << 8;
            if (i + 2 < length) n |= static_cast<uint32_t>(data[i + 2]);

            result.push_back(table[(n >> 18) & 0x3F]);
            result.push_back(table[(n >> 12) & 0x3F]);
            result.push_back((i + 1 < length) ? table[(n >> 6) & 0x3F] : '=');
            result.push_back((i + 2 < length) ? table[n & 0x3F] : '=');
        }
        return result;
    }

    std::string SignalingHandler::JsonExtractString(
        const std::string& json, const std::string& key)
    {
        std::string search = "\"" + key + "\"";
        // A key is followed by ':'. The same text can appear earlier as a value:
        // {"type":"candidate","candidate":"..."}.
        size_t pos = json.find(search);
        while (pos != std::string::npos)
        {
            pos = json.find_first_not_of(" \t\r\n", pos + search.size());
            if (pos == std::string::npos || json[pos] == ':') break;
            pos = json.find(search, pos);
        }
        if (pos == std::string::npos) return "";

        // Skip whitespace and colon
        while (pos < json.size() && (json[pos] == ' ' || json[pos] == ':')) ++pos;
        if (pos >= json.size() || json[pos] != '"') return "";

        ++pos; // skip opening quote
        std::string result;
        while (pos < json.size() && json[pos] != '"')
        {
            if (json[pos] == '\\' && pos + 1 < json.size())
            {
                ++pos;
                switch (json[pos])
                {
                case 'n': result += '\n'; break;
                case 'r': result += '\r'; break;
                case 't': result += '\t'; break;
                case '"': result += '"'; break;
                case '\\': result += '\\'; break;
                default: result += json[pos]; break;
                }
            }
            else
            {
                result += json[pos];
            }
            ++pos;
        }
        return result;
    }

    int SignalingHandler::JsonExtractInt(
        const std::string& json, const std::string& key, int defaultVal)
    {
        std::string search = "\"" + key + "\"";
        size_t pos = json.find(search);
        if (pos == std::string::npos) return defaultVal;

        pos += search.size();
        while (pos < json.size() && (json[pos] == ' ' || json[pos] == ':')) ++pos;
        if (pos >= json.size()) return defaultVal;

        std::string numStr;
        if (json[pos] == '-') { numStr += '-'; ++pos; }
        while (pos < json.size() && json[pos] >= '0' && json[pos] <= '9')
        {
            numStr += json[pos];
            ++pos;
        }
        if (numStr.empty() || numStr == "-") return defaultVal;
        return std::atoi(numStr.c_str());
    }

    std::string SignalingHandler::JsonEscapeString(const std::string& str)
    {
        std::string result;
        result.reserve(str.size() + 16);
        for (char c : str)
        {
            switch (c)
            {
            case '"':  result += "\\\""; break;
            case '\\': result += "\\\\"; break;
            case '\n': result += "\\n"; break;
            case '\r': result += "\\r"; break;
            case '\t': result += "\\t"; break;
            default:   result += c; break;
            }
        }
        return result;
    }

} // namespace nsdk::transport_webrtc

#endif // !NSDK_USE_UWEBSOCKETS

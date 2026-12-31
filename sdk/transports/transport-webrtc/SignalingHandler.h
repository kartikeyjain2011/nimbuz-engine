/*
 * NimbusStream SDK -- WebSocket Signaling Handler (libdatachannel)
 *
 * Handles WebSocket signaling for SDP/ICE exchange between browser clients
 * and the server. Two implementations:
 *
 *   NSDK_USE_UWEBSOCKETS: uWebSockets (production, 100K+ connections)
 *   Default: built-in select()-based RFC 6455 (dev/testing, <1024 connections)
 *
 * NVIDIA NVCF session REST API:
 *   POST /v1/streaming/creds    -- STUN + TURN credentials
 *   POST /v1/streaming/endsession -- end session lifecycle
 *   GET  /v1/streaming/ready    -- streaming readiness health check
 *   GET  /v1/streaming/startup  -- container startup health check
 *
 * Namespace: nsdk::transport_webrtc
 * MIT License -- Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "WebRTCServerSessionImpl.h"
#include "StreamTicketAuth.h"

#include <string>
#include <functional>
#include <thread>
#include <atomic>
#include <mutex>
#include <condition_variable>
#include <map>
#include <vector>
#include <cstdint>
#include <memory>
#include <chrono>

namespace nsdk::transport_webrtc { class WebRTCServerTransportImpl; }

#ifdef NSDK_USE_UWEBSOCKETS

// =========================================================================
// Production: uWebSockets
// =========================================================================

#include <uWebSockets/App.h>

namespace nsdk::transport_webrtc
{
    class SignalingHandler
    {
    public:
        SignalingHandler(WebRTCServerTransportImpl* transport);
        ~SignalingHandler();

        bool Start(uint16_t port, const std::string& path = "/ws");
        void Stop();
        bool IsRunning() const noexcept { return m_running.load(); }
        void SetIceServers(const std::string& iceServersJson);

        // Per-session ticket verification on the WebSocket upgrade. Kept
        // signature-compatible with the fallback implementation so the transport
        // configures signaling identically regardless of which backend is built.
        void SetTicketAuth(const std::string& secret, const std::string& sessionId, const std::string& vm)
        {
            m_ticketVerifier.Configure(secret, sessionId, vm);
        }
        void SetControlToken(const std::string& token) { m_controlToken = token; }

    private:
        struct PerSocketData
        {
            int64_t                         connectionId = 0;
            WebRTCServerSessionImpl::Ptr    session;
            std::string                     clientIP;
            bool                            joined = false;
        };

        void OnOpen(uWS::WebSocket<false, true, PerSocketData>* ws);
        void OnMessage(uWS::WebSocket<false, true, PerSocketData>* ws,
                       std::string_view message, uWS::OpCode opCode);
        void OnClose(uWS::WebSocket<false, true, PerSocketData>* ws,
                     int code, std::string_view message);
        void OnDrain(uWS::WebSocket<false, true, PerSocketData>* ws);

        void HandleSignalingMessage(PerSocketData* data,
                                    uWS::WebSocket<false, true, PerSocketData>* ws,
                                    const std::string& message);
        void SetupHttpRoutes(uWS::App& app);

        static std::string JsonExtractString(const std::string& json, const std::string& key);
        static int JsonExtractInt(const std::string& json, const std::string& key, int defaultVal = 0);
        static std::string JsonEscapeString(const std::string& str);

    private:
        WebRTCServerTransportImpl*          m_transport;
        std::thread                         m_serverThread;
        std::atomic<bool>                   m_running{false};
        std::atomic<int64_t>                m_nextConnectionId{1};
        void*                               m_loop = nullptr;

        std::mutex                          m_connectionsMutex;
        std::map<int64_t, uWS::WebSocket<false, true, PerSocketData>*> m_connections;

        std::mutex                          m_iceServersMutex;
        std::string                         m_iceServersJson;
        StreamTicketVerifier                m_ticketVerifier;
        std::string                         m_controlToken;
    };

} // namespace nsdk::transport_webrtc

#else // !NSDK_USE_UWEBSOCKETS -- built-in select()-based fallback

// =========================================================================
// Development/testing: built-in RFC 6455 with select()
// =========================================================================

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
    #endif
    #include <winsock2.h>
    using PlatformSocket = SOCKET;
    static constexpr PlatformSocket PLATFORM_INVALID_SOCKET = INVALID_SOCKET;
#else
    using PlatformSocket = int;
    static constexpr PlatformSocket PLATFORM_INVALID_SOCKET = -1;
#endif

namespace nsdk::transport_webrtc
{
    class SignalingHandler
    {
    public:
        SignalingHandler(WebRTCServerTransportImpl* transport);
        ~SignalingHandler();

        bool Start(uint16_t port, const std::string& path = "/ws");
        void Stop();
        bool IsRunning() const noexcept { return m_running.load(); }
        void SetIceServers(const std::string& iceServersJson);

        // Enable per-session ticket verification on the WebSocket upgrade.
        // Without it, anything that can reach this port can negotiate a stream.
        void SetTicketAuth(const std::string& secret, const std::string& sessionId, const std::string& vm);
        void SetControlToken(const std::string& token) { m_controlToken = token; }

        // Queue pipeline Close() off the accept thread. The seat is released
        // first so the next client is not answered with "session refused".
        void RequestTeardown(WebRTCServerSessionImpl::Ptr session);

        // Tell the client that owns this session that its player connected from
        // somewhere else, then let ServerLoop close its socket. Any thread.
        void NotifyReplaced(SessionHandle handle);

    private:
        enum WsOpcode : uint8_t
        {
            WS_OP_CONTINUATION = 0x0,
            WS_OP_TEXT         = 0x1,
            WS_OP_BINARY       = 0x2,
            WS_OP_CLOSE        = 0x8,
            WS_OP_PING         = 0x9,
            WS_OP_PONG         = 0xA,
        };

        struct ClientConnection
        {
            PlatformSocket                  fd = PLATFORM_INVALID_SOCKET;
            bool                            wsUpgraded = false;
            WebRTCServerSessionImpl::Ptr    session;
            std::vector<uint8_t>            recvBuffer;
            std::vector<uint8_t>            framePayload;
            WsOpcode                        fragmentOpcode = WS_OP_TEXT;
            bool                            inFragmentedMessage = false;
            bool                            protocolError = false;
            bool                            pingPending = false;
            // The upgrade carried a verified ticket for this VM's session.
            bool                            authorized = false;
            StreamPass                      pass;
            // The website's page: nested JSON and no DataChannels (WebAppProtocol.h).
            bool                            webApp = false;
            // Gathering starts before the offer is ready, and a page cannot use a
            // candidate before it has the offer. Both under m_clientsMutex.
            bool                            offerSent = false;
            std::vector<std::string>        earlyCandidates;
            // Set once: ServerLoop closes the socket with this code.
            uint16_t                        pendingClose = 0;
            std::chrono::steady_clock::time_point acceptedAt = std::chrono::steady_clock::now();
            std::chrono::steady_clock::time_point lastRecvAt = acceptedAt;
        };

        bool OpenListener(uint16_t port);
        void ServerLoop();
        void HandleClientData(int clientFd);

        bool PerformWebSocketHandshake(int clientFd, const std::string& request,
                                       const std::string& expectedPath);
        static std::string ExtractHeader(const std::string& request, const std::string& headerName);
        static std::string ComputeWebSocketAccept(const std::string& clientKey);
        static std::string Base64Encode(const unsigned char* data, size_t length);

        bool ParseWebSocketFrame(ClientConnection& client,
                                 WsOpcode& opcode, std::vector<uint8_t>& payload);
        bool SendWebSocketFrame(int clientFd, WsOpcode opcode,
                                const uint8_t* payload, size_t payloadLen);
        // Caller holds m_sendMutex.
        bool SendFrameLocked(int clientFd, WsOpcode opcode,
                             const uint8_t* payload, size_t payloadLen);

        void HandleMessage(int clientFd, const std::string& message);
        void SendRefusal(int clientFd, bool busy);
        void SendCandidate(int clientFd, SessionHandle handle, const std::string& message);
        void ReleaseCandidates(int clientFd, SessionHandle handle);
        void SendToClient(int clientFd, const std::string& message);
        // Sends only while clientFd still belongs to that session: the fd may be
        // recycled for another client before the old session is torn down.
        void SendToSession(int clientFd, SessionHandle handle, const std::string& message);
        void HandleHttpRequest(int clientFd, const std::string& request);

        static std::string JsonExtractString(const std::string& json, const std::string& key);
        static int JsonExtractInt(const std::string& json, const std::string& key, int defaultVal = 0);
        static std::string JsonEscapeString(const std::string& str);
        bool IsControlAuthorized(const std::string& request) const;

        void AddClient(int fd);
        // closeCode 0 drops the connection without a Close frame.
        void RemoveClient(int fd, uint16_t closeCode = 0);
        ClientConnection* GetClient(int fd);
        void CloseAllClients();

        // Teardown worker. Closing a WebRTC session blocks for as long as
        // GStreamer needs to stop the pipeline and libnice needs to shut ICE
        // down (seconds). Running that inline on the accept/select thread stops
        // the server accepting new sockets, which is what made a fast reconnect
        // hang at "connecting". Running it on a DETACHED thread fixed that but
        // introduced a shutdown race: the process could exit while the thread
        // still held a transport pointer.
        //
        // This queue keeps the accept loop responsive AND keeps teardown
        // joinable, so Stop() can wait for outstanding work instead of racing it.
        void TeardownLoop();
        void EnqueueTeardown(WebRTCServerSessionImpl::Ptr session);

    private:
        WebRTCServerTransportImpl*          m_transport;
        std::thread                         m_serverThread;
        std::atomic<bool>                   m_running{false};
        PlatformSocket                      m_serverFd = PLATFORM_INVALID_SOCKET;
        std::mutex                          m_iceServersMutex;
        std::string                         m_iceServersJson;
        // Serializes frame emission and socket close. Lock order: m_sendMutex,
        // then m_clientsMutex.
        std::mutex                          m_sendMutex;
        std::recursive_mutex                m_clientsMutex;
        std::map<int, ClientConnection>     m_clients;

        std::thread                             m_teardownThread;
        std::mutex                              m_teardownMutex;
        std::condition_variable                 m_teardownCv;
        std::vector<WebRTCServerSessionImpl::Ptr> m_teardownQueue;
        std::atomic<bool>                       m_teardownRunning{false};

        StreamTicketVerifier                    m_ticketVerifier;
        std::string                             m_controlToken;
        std::string                             m_wsPath = "/ws";
    };

} // namespace nsdk::transport_webrtc

#endif // NSDK_USE_UWEBSOCKETS

/*
 * NimbusStream SDK -- Centralized Signaling Gateway Client
 *
 * Replaces the built-in WebSocket server (SignalingHandler) with a client
 * that connects to the regional signaling gateway infrastructure.
 *
 * Architecture:
 *   - Each VM/worker connects to wss://{region}.signaling.playnimbuz.com/signal
 *   - Authenticates with session-scoped JWT worker token
 *   - Sends WORKER_REGISTER with capabilities
 *   - Relays SDP offers/answers and ICE candidates via gateway
 *   - Gateway handles browser ↔ worker message routing
 *
 * Enterprise Deployment Model:
 *   Bare Metal Node (gpu-node-use1-az1-001)
 *   ├── VNIC0 (vmbr0) → 10.100.1.0/24
 *   │   ├── VM 101 (10.100.1.101:8443) → streaming-vm-use1-az1-001-r101
 *   │   ├── VM 102 (10.100.1.102:8444) → streaming-vm-use1-az1-001-r102
 *   │   └── VM 10N (10.100.1.10N:844N)
 *   ├── VNIC1 (vmbr1) → 10.100.2.0/24
 *   │   └── VM 201-20N...
 *   └── VNIC2 (vmbr2) → 10.100.3.0/24
 *       └── VM 301-30N...
 *
 * Each VM:
 *   - Unique vmId (e.g., "vm-use1-az1-001-r101")
 *   - Belongs to hostId (e.g., "gpu-node-use1-az1-001")
 *   - Has dedicated port for WebRTC (8443-8500)
 *   - Connects to regional signaling gateway
 *   - Reports capabilities (GPU type, codecs, max resolution/bitrate)
 *
 * Protocol: See backend/signaling-server/PROTOCOL.md
 *
 * Namespace: nsdk::transport_webrtc
 * MIT License -- Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "WebRTCServerSessionImpl.h"

#include <string>
#include <functional>
#include <thread>
#include <atomic>
#include <mutex>
#include <memory>
#include <chrono>
#include <deque>

// Forward declarations
namespace nsdk::transport_webrtc { class WebRTCServerTransportImpl; }

namespace nsdk::transport_webrtc
{
    // =========================================================================
    // Configuration for centralized signaling
    // =========================================================================
    struct CentralizedSignalingConfig
    {
        // Gateway connection
        std::string signalingUrl;          // wss://use1.signaling.playnimbuz.com/signal
        std::string workerToken;           // JWT with sid, role=worker, vmId, hostId

        // VM identity
        std::string sessionId;             // sess_abc123
        std::string vmId;                  // vm-use1-az1-001-r101
        std::string hostId;                // gpu-node-use1-az1-001
        std::string region;                // us-east-1
        std::string zone;                  // us-east-1a
        std::string publicIp;              // ICE host candidate advertised by worker

        // Worker capabilities
        std::string gpuType;               // RTX-4090, A10G, L40S
        std::vector<std::string> codecs;   // ["h264", "hevc", "av1"]
        std::string maxResolution;         // "3840x2160"
        int64_t maxBitrate;                // 50000000 (50 Mbps)

        // Connection behavior
        bool autoReconnect = true;
        int reconnectDelayMs = 2000;
        int reconnectMaxDelayMs = 30000;
        int heartbeatIntervalMs = 15000;   // 15s (gateway timeout = 30s)
        int connectionTimeoutMs = 10000;   // 10s for initial connect

        CentralizedSignalingConfig()
            : maxBitrate(50000000)
            , codecs{"h264", "hevc", "av1"}
            , maxResolution("3840x2160")
        {}
    };

    // =========================================================================
    // Signaling message types (PROTOCOL.md)
    // =========================================================================
    enum class SignalingMessageType
    {
        // Worker → Gateway
        WORKER_REGISTER,
        OFFER,
        ICE_CANDIDATE,
        HEARTBEAT,
        WORKER_READY,
        WORKER_STATS,

        // Gateway → Worker
        WORKER_REGISTERED,
        PEER_JOINED,
        ANSWER,
        PEER_ICE_CANDIDATE,
        PEER_LEFT,
        SHUTDOWN_REQUEST,
        ERROR_MSG,
        HEARTBEAT_ACK,

        UNKNOWN
    };

    struct SignalingMessage
    {
        SignalingMessageType type;
        std::string payload;  // JSON string
        std::chrono::steady_clock::time_point timestamp;
    };

    // =========================================================================
    // CentralizedSignalingClient
    //
    // Replaces SignalingHandler's server mode with client mode.
    // Connects to regional signaling gateway, authenticates with worker token,
    // relays SDP/ICE messages between WebRTCServerSessionImpl and browser.
    // =========================================================================
    class CentralizedSignalingClient
    {
    public:
        using Ptr = std::shared_ptr<CentralizedSignalingClient>;

        // Callbacks for transport integration
        using OnConnectedCallback = std::function<void()>;
        using OnDisconnectedCallback = std::function<void(const std::string& reason)>;
        using OnPeerJoinedCallback = std::function<void(const std::string& clientId, bool hdr10)>;
        using OnAnswerCallback = std::function<void(const std::string& sdp)>;
        using OnIceCandidateCallback = std::function<void(const std::string& candidate, 
                                                          const std::string& sdpMid, 
                                                          int sdpMLineIndex)>;
        using OnPeerLeftCallback = std::function<void(const std::string& reason)>;
        using OnErrorCallback = std::function<void(const std::string& error)>;

        CentralizedSignalingClient(WebRTCServerTransportImpl* transport);
        ~CentralizedSignalingClient();

        // Lifecycle
        bool Start(const CentralizedSignalingConfig& config);
        void Stop();
        bool IsConnected() const noexcept { return m_connected.load(); }
        bool IsRegistered() const noexcept { return m_registered.load(); }

        // Send messages to gateway
        bool SendOffer(const std::string& sdp);
        bool SendIceCandidate(const std::string& candidate, 
                             const std::string& sdpMid, 
                             int sdpMLineIndex);
        bool SendWorkerReady();
        bool SendWorkerStats(const std::string& statsJson);

        // Callbacks (called by transport)
        void SetOnConnected(OnConnectedCallback cb) { m_onConnected = std::move(cb); }
        void SetOnDisconnected(OnDisconnectedCallback cb) { m_onDisconnected = std::move(cb); }
        void SetOnPeerJoined(OnPeerJoinedCallback cb) { m_onPeerJoined = std::move(cb); }
        void SetOnAnswer(OnAnswerCallback cb) { m_onAnswer = std::move(cb); }
        void SetOnIceCandidate(OnIceCandidateCallback cb) { m_onIceCandidate = std::move(cb); }
        void SetOnPeerLeft(OnPeerLeftCallback cb) { m_onPeerLeft = std::move(cb); }
        void SetOnError(OnErrorCallback cb) { m_onError = std::move(cb); }

        // Status
        std::string GetConnectionStatus() const;
        int64_t GetUptime() const;
        int64_t GetMessagesSent() const { return m_messagesSent.load(); }
        int64_t GetMessagesReceived() const { return m_messagesReceived.load(); }

    private:
        // Connection lifecycle
        void ConnectLoop();
        bool ConnectToGateway();
        void DisconnectFromGateway(const std::string& reason);
        bool SendWorkerRegister();

        // Message handling
        void ReceiveLoop();
        void HandleIncomingMessage(const std::string& rawMessage);
        void ProcessMessage(const SignalingMessage& msg);

        // Heartbeat
        void HeartbeatLoop();
        void SendHeartbeat();

        // Message queue (thread-safe send)
        void QueueMessage(const SignalingMessage& msg);
        bool SendQueuedMessages();

        // JSON helpers
        static std::string BuildWorkerRegisterJson(const CentralizedSignalingConfig& config);
        static std::string BuildOfferJson(const std::string& sdp);
        static std::string BuildIceCandidateJson(const std::string& candidate,
                                                 const std::string& sdpMid,
                                                 int sdpMLineIndex);
        static std::string BuildHeartbeatJson();
        static std::string BuildWorkerStatsJson(const std::string& statsJson);
        static SignalingMessageType ParseMessageType(const std::string& typeStr);
        static std::string JsonExtractString(const std::string& json, const std::string& key);
        static int JsonExtractInt(const std::string& json, const std::string& key, int defaultVal);
        static std::string JsonEscapeString(const std::string& str);

        // WebSocket helpers (implementation uses libwebsockets or similar)
        struct WebSocketImpl;
        std::unique_ptr<WebSocketImpl> m_ws;

    private:
        WebRTCServerTransportImpl*          m_transport;
        CentralizedSignalingConfig          m_config;

        // Connection state
        std::atomic<bool>                   m_running{false};
        std::atomic<bool>                   m_connected{false};
        std::atomic<bool>                   m_connecting{false};
        std::atomic<bool>                   m_registered{false};
        std::atomic<int>                    m_generation{0};
        std::chrono::steady_clock::time_point m_connectTime;
        std::chrono::steady_clock::time_point m_lastHeartbeat;
        std::chrono::steady_clock::time_point m_lastHeartbeatAck;

        // Threads
        std::thread                         m_connectThread;
        std::thread                         m_receiveThread;
        std::thread                         m_heartbeatThread;

        // Message queue
        std::mutex                          m_sendQueueMutex;
        std::deque<SignalingMessage>        m_sendQueue;

        // Callbacks
        OnConnectedCallback                 m_onConnected;
        OnDisconnectedCallback              m_onDisconnected;
        OnPeerJoinedCallback                m_onPeerJoined;
        OnAnswerCallback                    m_onAnswer;
        OnIceCandidateCallback              m_onIceCandidate;
        OnPeerLeftCallback                  m_onPeerLeft;
        OnErrorCallback                     m_onError;

        // Metrics
        std::atomic<int64_t>                m_messagesSent{0};
        std::atomic<int64_t>                m_messagesReceived{0};
        std::atomic<int>                    m_reconnectAttempts{0};
        int                                 m_currentReconnectDelay;
    };

} // namespace nsdk::transport_webrtc

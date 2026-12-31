/*
 * NimbusStream SDK -- Centralized Signaling Gateway Client Implementation
 *
 * Based on:
 * - NVIDIA CloudXR 6.0 signaling pattern (proxy-based WebSocket)
 * - libdatachannel rtc::WebSocket client implementation
 * - AWS GameLift Streams regional signaling architecture
 *
 * Reference implementations:
 * - CloudXR Framework remoteSecure connection type
 * - libdatachannel WebSocket client (rtcCreateWebSocket)
 * - NVIDIA NVCF streaming functions pattern
 *
 * Enterprise deployment model:
 * - Each VM connects to regional signaling gateway
 * - Worker tokens minted by Session Manager (1hr TTL)
 * - ICE with STUN for NAT traversal
 * - Direct P2P media path (signaling gateway not in media path)
 * - Heartbeat every 15s, reconnect on failure
 *
 * Namespace: nsdk::transport_webrtc
 * MIT License -- Copyright (c) 2025 NimbusPlay
 */

#include "CentralizedSignalingClient.h"
#include "WebRTCServerTransportImpl.h"

#include <json/json.h>  // jsoncpp for JSON parsing
#include <chrono>
#include <thread>
#include <algorithm>
#include <cstring>
#include <iomanip>
#include <sstream>

// Platform-specific WebSocket implementation
#ifdef NSDK_USE_LIBDATACHANNEL
    #include <rtc/rtc.h>  // libdatachannel
#else
    // Fallback: use a lightweight WebSocket library like websocketpp or IXWebSocket
    #include <IXWebSocket.h>
    using namespace ix;
#endif

namespace
{
    std::string UrlEncode(const std::string& value)
    {
        std::ostringstream out;
        out << std::uppercase << std::hex;
        for (const unsigned char c : value)
        {
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                c == '.' || c == '~')
            {
                out << static_cast<char>(c);
            }
            else
            {
                out << '%' << std::setw(2) << std::setfill('0')
                    << static_cast<int>(c);
            }
        }
        return out.str();
    }
}

namespace nsdk::transport_webrtc
{
    // =========================================================================
    // WebSocket Implementation (libdatachannel or fallback)
    // =========================================================================
    
#ifdef NSDK_USE_LIBDATACHANNEL
    
    struct CentralizedSignalingClient::WebSocketImpl
    {
        int wsId = -1;
        std::atomic<bool> connected{false};
        std::function<void(const std::string&)> onMessage;
        std::function<void()> onOpen;
        std::function<void(const std::string&)> onClose;
        std::function<void(const std::string&)> onError;
        
        bool Connect(const std::string& url)
        {
            wsId = rtcCreateWebSocket(url.c_str());
            if (wsId < 0) {
                return false;
            }
            
            // Set callbacks
            rtcSetOpenCallback(wsId, [](int id, void* ptr) {
                auto* self = static_cast<WebSocketImpl*>(ptr);
                self->connected = true;
                if (self->onOpen) self->onOpen();
            });
            
            rtcSetMessageCallback(wsId, [](int id, const char* message, int size, void* ptr) {
                auto* self = static_cast<WebSocketImpl*>(ptr);
                if (self->onMessage) {
                    std::string msg(message, size > 0 ? size : strlen(message));
                    self->onMessage(msg);
                }
            });
            
            rtcSetClosedCallback(wsId, [](int id, void* ptr) {
                auto* self = static_cast<WebSocketImpl*>(ptr);
                self->connected = false;
                if (self->onClose) self->onClose("Connection closed");
            });
            
            rtcSetErrorCallback(wsId, [](int id, const char* error, void* ptr) {
                auto* self = static_cast<WebSocketImpl*>(ptr);
                if (self->onError) self->onError(error);
            });
            
            rtcSetUserPointer(wsId, this);
            return true;
        }
        
        bool Send(const std::string& message)
        {
            if (wsId < 0 || !connected) return false;
            return rtcSendMessage(wsId, message.c_str(), -1) == RTC_ERR_SUCCESS;
        }
        
        void Close()
        {
            if (wsId >= 0) {
                rtcClose(wsId);
                rtcDelete(wsId);
                wsId = -1;
            }
            connected = false;
        }
        
        ~WebSocketImpl()
        {
            Close();
        }
    };
    
#else // Fallback: IXWebSocket
    
    struct CentralizedSignalingClient::WebSocketImpl
    {
        // Other threads send while the socket is being replaced or closed.
        std::mutex wsMutex;
        std::shared_ptr<WebSocket> ws;
        std::atomic<bool> connected{false};
        std::function<void(const std::string&)> onMessage;
        std::function<void()> onOpen;
        std::function<void(const std::string&)> onClose;
        std::function<void(const std::string&)> onError;
        
        bool Connect(const std::string& url)
        {
            auto next = std::make_shared<WebSocket>();
            next->setUrl(url);

            // Production WSS must validate both the CA chain and the hostname.
            // IXWebSocket's SYSTEM trust store is the documented default, but
            // set it explicitly so a future library/default change cannot
            // silently turn peer verification off.
            SocketTLSOptions tls;
            tls.caFile = "SYSTEM";
            tls.disable_hostname_validation = false;
            next->setTLSOptions(tls);
            next->setHandshakeTimeout(10);

            // This class owns the reconnect/backoff policy. Disable the
            // library's second reconnect loop or two concurrent attempts can
            // race and register the worker twice.
            next->disableAutomaticReconnection();
            
            next->setOnMessageCallback([this](const WebSocketMessagePtr& msg) {
                if (msg->type == WebSocketMessageType::Message) {
                    if (onMessage) onMessage(msg->str);
                } else if (msg->type == WebSocketMessageType::Open) {
                    connected = true;
                    if (onOpen) onOpen();
                } else if (msg->type == WebSocketMessageType::Close) {
                    connected = false;
                    if (onClose) onClose("Connection closed");
                } else if (msg->type == WebSocketMessageType::Error) {
                    if (onError) onError(msg->errorInfo.reason);
                }
            });
            
            {
                std::lock_guard<std::mutex> lock(wsMutex);
                ws = next;
            }
            next->start();
            return true;
        }
        
        bool Send(const std::string& message)
        {
            std::shared_ptr<WebSocket> current;
            {
                std::lock_guard<std::mutex> lock(wsMutex);
                current = ws;
            }
            if (!current || !connected) return false;
            auto result = current->sendText(message);
            return result.success;
        }
        
        void Close()
        {
            std::shared_ptr<WebSocket> current;
            {
                std::lock_guard<std::mutex> lock(wsMutex);
                current.swap(ws);
            }
            if (current) current->stop();
            connected = false;
        }
        
        ~WebSocketImpl()
        {
            Close();
        }
    };
    
#endif
    
    // =========================================================================
    // CentralizedSignalingClient Implementation
    // =========================================================================
    
    CentralizedSignalingClient::CentralizedSignalingClient(WebRTCServerTransportImpl* transport)
        : m_transport(transport)
        , m_currentReconnectDelay(0)
    {
        m_ws = std::make_unique<WebSocketImpl>();
    }
    
    CentralizedSignalingClient::~CentralizedSignalingClient()
    {
        Stop();
    }
    
    bool CentralizedSignalingClient::Start(const CentralizedSignalingConfig& config)
    {
        if (m_running.load()) {
            return false;  // Already running
        }
        
        m_config = config;
        m_running = true;
        m_currentReconnectDelay = m_config.reconnectDelayMs;
        
        // Set up WebSocket callbacks
        m_ws->onOpen = [this]() {
            m_connecting = false;
            m_connected = true;
            m_connectTime = std::chrono::steady_clock::now();
            m_lastHeartbeat = m_connectTime;
            m_lastHeartbeatAck = m_connectTime;
            m_reconnectAttempts = 0;
            m_currentReconnectDelay = m_config.reconnectDelayMs;
            
            // Send WORKER_REGISTER immediately
            if (!SendWorkerRegister()) {
                // Closing here would make IXWebSocket::stop() join the thread
                // running this callback. ConnectLoop replaces the socket.
                m_connected = false;
                if (m_onError) {
                    m_onError("Failed to send WORKER_REGISTER");
                }
                return;
            }
            
            if (m_onConnected) {
                m_onConnected();
            }
        };
        
        m_ws->onMessage = [this](const std::string& message) {
            // jsoncpp throws on type and range mismatches; escaping this library
            // callback would terminate the process.
            try {
                HandleIncomingMessage(message);
            } catch (const std::exception& e) {
                if (m_onError) {
                    m_onError(std::string("Rejected gateway message: ") + e.what());
                }
            }
        };
        
        m_ws->onClose = [this](const std::string& reason) {
            m_connecting = false;
            m_connected = false;
            m_registered = false;
            
            if (m_onDisconnected) {
                m_onDisconnected(reason);
            }
            
            // ConnectLoop owns retry/backoff. Reconnecting from IXWebSocket's
            // callback thread races that loop and can create two sockets.
        };
        
        m_ws->onError = [this](const std::string& error) {
            m_connecting = false;
            if (m_onError) {
                m_onError(error);
            }
        };
        
        // Start connection thread
        m_connectThread = std::thread(&CentralizedSignalingClient::ConnectLoop, this);
        
        // Start heartbeat thread
        m_heartbeatThread = std::thread(&CentralizedSignalingClient::HeartbeatLoop, this);
        
        return true;
    }
    
    void CentralizedSignalingClient::Stop()
    {
        if (!m_running.load()) {
            return;
        }
        
        m_running = false;
        m_connecting = false;
        m_connected = false;
        m_registered = false;
        
        // Close WebSocket
        if (m_ws) {
            m_ws->Close();
        }
        
        // Wait for threads
        if (m_connectThread.joinable()) {
            m_connectThread.join();
        }
        if (m_heartbeatThread.joinable()) {
            m_heartbeatThread.join();
        }
    }
    
    void CentralizedSignalingClient::ConnectLoop()
    {
        while (m_running.load()) {
            if (!m_connected.load()) {
                // Connect() is asynchronous, so back off until onOpen resets the
                // delay; its return value says nothing about the handshake.
                ConnectToGateway();
                const int delay = m_currentReconnectDelay;
                for (int waited = 0;
                     waited < delay && m_running.load() && !m_connected.load();
                     waited += 100) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
                if (!m_connected.load()) {
                    m_currentReconnectDelay = std::min(
                        delay * 2, m_config.reconnectMaxDelayMs);
                }
            } else {
                std::this_thread::sleep_for(std::chrono::seconds(1));
            }
        }
    }
    
    bool CentralizedSignalingClient::ConnectToGateway()
    {
        if (m_connected.load()) {
            return true;
        }
        bool expected = false;
        if (!m_connecting.compare_exchange_strong(expected, true))
            return false; // another attempt is already in flight

        // Closing the previous socket runs its onClose, which clears the flag.
        m_ws->Close();
        m_connecting = true;

        // Build WebSocket URL with token
        std::string url = m_config.signalingUrl;
        if (url.find('?') == std::string::npos) {
            url += "?token=" + UrlEncode(m_config.workerToken);
        } else {
            url += "&token=" + UrlEncode(m_config.workerToken);
        }
        
        m_reconnectAttempts++;
        
        bool success = m_ws->Connect(url);
        
        if (!success) {
            m_connecting = false;
            // Exponential backoff
            m_currentReconnectDelay = std::min(
                m_currentReconnectDelay * 2,
                m_config.reconnectMaxDelayMs
            );
        }
        
        return success;
    }
    
    void CentralizedSignalingClient::DisconnectFromGateway(const std::string& reason)
    {
        if (m_ws) {
            m_ws->Close();
        }
        m_connected = false;
        m_registered = false;
        
        if (m_onDisconnected) {
            m_onDisconnected(reason);
        }
    }
    
    bool CentralizedSignalingClient::SendWorkerRegister()
    {
        std::string json = BuildWorkerRegisterJson(m_config);
        bool sent = m_ws->Send(json);

        if (sent) {
            m_messagesSent++;
            // NOTE: registration is NOT complete until the gateway replies with
            // WORKER_REGISTERED. Marking it here would let the worker emit an
            // OFFER into a session the gateway has not yet bound it to, which
            // the gateway rejects as "not registered" and which loses the offer.
        }

        return sent;
    }
    
    void CentralizedSignalingClient::HandleIncomingMessage(const std::string& rawMessage)
    {
        m_messagesReceived++;
        
        SignalingMessage msg;
        msg.timestamp = std::chrono::steady_clock::now();
        
        // Parse JSON
        Json::Value root;
        Json::CharReaderBuilder builder;
        std::string errs;
        std::istringstream stream(rawMessage);
        
        if (!Json::parseFromStream(builder, stream, &root, &errs)) {
            if (m_onError) {
                m_onError("Failed to parse JSON: " + errs);
            }
            return;
        }
        
        std::string typeStr = root["type"].asString();
        msg.type = ParseMessageType(typeStr);
        msg.payload = rawMessage;
        
        ProcessMessage(msg);
    }
    
    void CentralizedSignalingClient::ProcessMessage(const SignalingMessage& msg)
    {
        Json::Value root;
        Json::CharReaderBuilder builder;
        std::string errs;
        std::istringstream stream(msg.payload);
        Json::parseFromStream(builder, stream, &root, &errs);
        
        // PROTOCOL v1 (backend/signaling-server/PROTOCOL.md): every field lives
        // under `payload`. Reading them from the envelope root — as this did —
        // silently yields empty SDP and candidates, so negotiation fails with no
        // parse error to point at.
        const Json::Value& payload = root.isMember("payload") ? root["payload"] : root;
        const int incomingGeneration = root.get("generation", 0).asInt();

        // ANSWER/ICE from an older browser PeerConnection can arrive after a
        // reconnect. Applying them to the fresh webrtcbin session corrupts the
        // negotiation, so discard anything older than PEER_JOINED's generation.
        if ((msg.type == SignalingMessageType::ANSWER ||
             msg.type == SignalingMessageType::PEER_ICE_CANDIDATE) &&
            incomingGeneration < m_generation.load())
        {
            return;
        }

        switch (msg.type) {
            case SignalingMessageType::WORKER_REGISTERED: {
                // The gateway has bound this connection to the session. Only now
                // may the worker send SDP.
                m_registered = true;
                break;
            }

            case SignalingMessageType::PEER_JOINED: {
                // A browser joined for a new negotiation generation. The worker
                // answers this by generating a fresh offer.
                const int generation = payload.get("generation", incomingGeneration).asInt();
                m_generation.store(std::max(0, generation));
                std::string clientId = payload.get("role", "browser").asString();
                if (m_onPeerJoined) {
                    const Json::Value& caps = payload["capabilities"];
                    m_onPeerJoined(clientId, caps.isObject() &&
                                   caps.get("dynamicRange", "").asString() == "hdr10");
                }
                break;
            }

            case SignalingMessageType::ANSWER: {
                std::string sdp = payload["sdp"].asString();
                if (m_onAnswer) {
                    m_onAnswer(sdp);
                }
                break;
            }

            case SignalingMessageType::PEER_ICE_CANDIDATE: {
                // A null candidate is the end-of-candidates sentinel (RFC 8838);
                // asString() on null yields "", which the caller ignores.
                std::string candidate = payload["candidate"].asString();
                std::string sdpMid = payload["sdpMid"].asString();
                int sdpMLineIndex = payload.get("sdpMLineIndex", 0).asInt();
                if (m_onIceCandidate) {
                    m_onIceCandidate(candidate, sdpMid, sdpMLineIndex);
                }
                break;
            }

            case SignalingMessageType::PEER_LEFT: {
                std::string reason = payload.get("reason", "peer_left").asString();
                if (m_onPeerLeft) {
                    m_onPeerLeft(reason);
                }
                break;
            }

            case SignalingMessageType::ERROR_MSG: {
                std::string error = payload.get("message", "signaling error").asString();
                if (m_onError) {
                    m_onError(error);
                }
                break;
            }

            case SignalingMessageType::SHUTDOWN_REQUEST: {
                // The gateway pod is draining. Treat it as a peer loss so the
                // worker tears down cleanly instead of waiting for a dead socket.
                if (m_onPeerLeft) {
                    m_onPeerLeft("gateway_shutdown");
                }
                break;
            }

            case SignalingMessageType::HEARTBEAT_ACK: {
                m_lastHeartbeatAck = std::chrono::steady_clock::now();
                break;
            }
            
            default:
                // Unknown message type, ignore
                break;
        }
    }
    
    void CentralizedSignalingClient::HeartbeatLoop()
    {
        while (m_running.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(m_config.heartbeatIntervalMs));
            
            if (m_connected.load() && m_registered.load()) {
                const auto now = std::chrono::steady_clock::now();
                const auto sinceAck = std::chrono::duration_cast<std::chrono::milliseconds>(
                    now - m_lastHeartbeatAck).count();
                if (sinceAck > static_cast<int64_t>(m_config.heartbeatIntervalMs) * 3)
                {
                    DisconnectFromGateway("heartbeat acknowledgement timeout");
                    continue;
                }
                SendHeartbeat();
            }
        }
    }
    
    // =========================================================================
    // Outbound envelopes (PROTOCOL v1)
    //
    // Every message is { type, sessionId, timestamp, v, payload }. The gateway
    // validates this shape and rejects anything else before routing, so the
    // envelope is built in one place rather than assembled per call site.
    // =========================================================================
    namespace
    {
        constexpr int kProtocolVersion = 1;

        Json::Value BuildEnvelope(const std::string& type, const std::string& sessionId)
        {
            Json::Value root;
            root["type"] = type;
            root["sessionId"] = sessionId;
            root["v"] = kProtocolVersion;
            root["timestamp"] = static_cast<Json::Int64>(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count());
            return root;
        }

        std::string Serialize(const Json::Value& root)
        {
            Json::StreamWriterBuilder writer;
            // Compact output: signaling frames are size-capped by the gateway.
            writer["indentation"] = "";
            return Json::writeString(writer, root);
        }
    }

    void CentralizedSignalingClient::SendHeartbeat()
    {
        Json::Value root = BuildEnvelope("HEARTBEAT", m_config.sessionId);
        root["payload"]["connectionState"] = m_registered.load() ? "registered" : "connected";

        if (m_ws->Send(Serialize(root))) {
            m_messagesSent++;
            m_lastHeartbeat = std::chrono::steady_clock::now();
        }
    }
    
    bool CentralizedSignalingClient::SendOffer(const std::string& sdp)
    {
        if (!m_connected.load() || !m_registered.load()) {
            return false;
        }

        Json::Value root = BuildEnvelope("OFFER", m_config.sessionId);
        root["generation"] = m_generation.load();
        root["payload"]["sdp"] = sdp;
        root["payload"]["codec"] = m_config.codecs.empty() ? "h264" : m_config.codecs.front();
        root["payload"]["preferredBitrate"] = static_cast<Json::Int64>(m_config.maxBitrate);

        bool sent = m_ws->Send(Serialize(root));
        if (sent) {
            m_messagesSent++;
        }
        return sent;
    }
    
    bool CentralizedSignalingClient::SendIceCandidate(const std::string& candidate,
                                                       const std::string& sdpMid,
                                                       int sdpMLineIndex)
    {
        if (!m_connected.load() || !m_registered.load()) {
            return false;
        }

        Json::Value root = BuildEnvelope("ICE_CANDIDATE", m_config.sessionId);
        root["generation"] = m_generation.load();
        if (candidate.empty()) {
            // End-of-candidates sentinel (RFC 8838) — must be null, not "".
            root["payload"]["candidate"] = Json::Value(Json::nullValue);
        } else {
            root["payload"]["candidate"] = candidate;
            root["payload"]["sdpMid"] = sdpMid;
            root["payload"]["sdpMLineIndex"] = sdpMLineIndex;
        }

        bool sent = m_ws->Send(Serialize(root));
        if (sent) {
            m_messagesSent++;
        }
        return sent;
    }
    
    bool CentralizedSignalingClient::SendWorkerReady()
    {
        if (!m_connected.load() || !m_registered.load()) {
            return false;
        }

        Json::Value root = BuildEnvelope("WORKER_READY", m_config.sessionId);
        root["generation"] = m_generation.load();
        root["payload"]["streamRunning"] = true;

        bool sent = m_ws->Send(Serialize(root));
        if (sent) {
            m_messagesSent++;
        }
        return sent;
    }
    
    bool CentralizedSignalingClient::SendWorkerStats(const std::string& statsJson)
    {
        if (!m_connected.load() || !m_registered.load()) {
            return false;
        }

        // Stats ride on the heartbeat: the protocol has no WORKER_STATS type,
        // and an unknown type is rejected by the gateway's validator.
        Json::Value root = BuildEnvelope("HEARTBEAT", m_config.sessionId);
        root["payload"]["connectionState"] = "registered";

        Json::Value stats;
        Json::CharReaderBuilder reader;
        std::string errs;
        std::istringstream stream(statsJson);
        if (Json::parseFromStream(reader, stream, &stats, &errs)) {
            root["payload"]["stats"] = stats;
        }

        bool sent = m_ws->Send(Serialize(root));
        if (sent) {
            m_messagesSent++;
        }
        return sent;
    }
    
    std::string CentralizedSignalingClient::GetConnectionStatus() const
    {
        if (!m_running.load()) return "stopped";
        if (!m_connected.load()) return "disconnected";
        if (!m_registered.load()) return "connected";
        return "registered";
    }
    
    int64_t CentralizedSignalingClient::GetUptime() const
    {
        if (!m_connected.load()) return 0;
        
        auto now = std::chrono::steady_clock::now();
        return std::chrono::duration_cast<std::chrono::seconds>(
            now - m_connectTime
        ).count();
    }
    
    // =========================================================================
    // JSON Helper Functions
    // =========================================================================
    
    std::string CentralizedSignalingClient::BuildWorkerRegisterJson(const CentralizedSignalingConfig& config)
    {
        Json::Value root = BuildEnvelope("WORKER_REGISTER", config.sessionId);

        // workerId is REQUIRED by the gateway validator; fall back to the vmId
        // so registration never fails on an unset field.
        root["payload"]["workerId"] = config.vmId.empty() ? config.sessionId : config.vmId;
        root["payload"]["region"] = config.region;
        root["payload"]["publicIp"] = config.publicIp;
        root["payload"]["hostId"] = config.hostId;

        Json::Value videoCodecs(Json::arrayValue);
        for (const auto& codec : config.codecs) {
            videoCodecs.append(codec);
        }
        Json::Value audioCodecs(Json::arrayValue);
        audioCodecs.append("opus");

        Json::Value capabilities;
        capabilities["videoCodecs"] = videoCodecs;
        capabilities["audioCodecs"] = audioCodecs;
        capabilities["maxResolution"] = config.maxResolution;
        capabilities["maxBitrate"] = static_cast<Json::Int64>(config.maxBitrate);
        capabilities["gpu"] = config.gpuType;

        root["payload"]["capabilities"] = capabilities;

        return Serialize(root);
    }
    
    SignalingMessageType CentralizedSignalingClient::ParseMessageType(const std::string& typeStr)
    {
        if (typeStr == "WORKER_REGISTERED") return SignalingMessageType::WORKER_REGISTERED;
        if (typeStr == "PEER_JOINED") return SignalingMessageType::PEER_JOINED;
        if (typeStr == "ANSWER") return SignalingMessageType::ANSWER;
        if (typeStr == "PEER_ICE_CANDIDATE" || typeStr == "ICE_CANDIDATE") return SignalingMessageType::PEER_ICE_CANDIDATE;
        if (typeStr == "PEER_LEFT") return SignalingMessageType::PEER_LEFT;
        if (typeStr == "SESSION_ENDED") return SignalingMessageType::PEER_LEFT;
        if (typeStr == "SHUTDOWN_REQUEST") return SignalingMessageType::SHUTDOWN_REQUEST;
        if (typeStr == "ERROR" || typeStr == "ERROR_MSG") return SignalingMessageType::ERROR_MSG;
        if (typeStr == "HEARTBEAT_ACK") return SignalingMessageType::HEARTBEAT_ACK;
        return SignalingMessageType::UNKNOWN;
    }
    
} // namespace nsdk::transport_webrtc

/*
 * NimbusStream SDK -- WebRTC Server Init Parameters
 *
 * AMD reference: transport-amd/ServerTransportImpl.h (ServerInitParametersAMD)
 * NVIDIA reference: Omniverse StreamSDK IServer::Config
 *
 * Namespace: nsdk::transport_webrtc
 *
 * This is the WebRTC-specific configuration that extends ServerInitParameters.
 * Consumed by the GStreamer webrtcbin engine (WebRTCServerSessionImpl).
 *
 * MIT License -- Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "../transport-common/ServerTransport.h"

#include <string>
#include <vector>
#include <cstdint>

namespace nsdk::transport_webrtc
{
    using namespace nsdk::transport_common;

    class WebRTCServerInitParams : public ServerTransport::ServerInitParameters
    {
    public:
        WebRTCServerInitParams() = default;

        // -- Signaling --
        inline uint16_t GetSignalingPort() const noexcept { return m_signalingPort; }
        inline void SetSignalingPort(uint16_t port) noexcept { m_signalingPort = port; }

        inline const std::string& GetSignalingPath() const noexcept { return m_signalingPath; }
        inline void SetSignalingPath(const std::string& path) noexcept { m_signalingPath = path; }

        // -- Health/Control endpoint --
        inline uint16_t GetControlPort() const noexcept { return m_controlPort; }
        inline void SetControlPort(uint16_t port) noexcept { m_controlPort = port; }

        // -- STUN/TURN --
        struct IceServer
        {
            std::string url;        // e.g. "stun:stun.l.google.com:19302"
            std::string username;   // TURN username (empty for STUN)
            std::string credential; // TURN password (empty for STUN)
        };

        inline const std::vector<IceServer>& GetIceServers() const noexcept { return m_iceServers; }
        inline void AddIceServer(const IceServer& server) noexcept { m_iceServers.push_back(server); }
        inline void AddIceServer(const std::string& url, const std::string& username = "",
                                 const std::string& credential = "") noexcept
        {
            m_iceServers.push_back({url, username, credential});
        }
        inline void ClearIceServers() noexcept { m_iceServers.clear(); }

        // -- Video codec --
        inline const std::string& GetVideoCodec() const noexcept { return m_videoCodec; }
        inline void SetVideoCodec(const std::string& codec) noexcept { m_videoCodec = codec; }

        // -- Audio codec --
        inline const std::string& GetAudioCodec() const noexcept { return m_audioCodec; }
        inline void SetAudioCodec(const std::string& codec) noexcept { m_audioCodec = codec; }

        // -- Resolution / FPS --
        inline int32_t GetWidth() const noexcept { return m_width; }
        inline void SetWidth(int32_t w) noexcept { m_width = w; }

        inline int32_t GetHeight() const noexcept { return m_height; }
        inline void SetHeight(int32_t h) noexcept { m_height = h; }

        inline float GetTargetFPS() const noexcept { return m_targetFPS; }
        inline void SetTargetFPS(float fps) noexcept { m_targetFPS = fps; }

        inline uint32_t GetTargetBitrate() const noexcept { return m_targetBitrate; }
        inline void SetTargetBitrate(uint32_t bps) noexcept { m_targetBitrate = bps; }

        // -- Media port range --
        inline uint16_t GetMinMediaPort() const noexcept { return m_minMediaPort; }
        inline void SetMinMediaPort(uint16_t port) noexcept { m_minMediaPort = port; }

        inline uint16_t GetMaxMediaPort() const noexcept { return m_maxMediaPort; }
        inline void SetMaxMediaPort(uint16_t port) noexcept { m_maxMediaPort = port; }

        // -- Stream port --
        inline uint16_t GetStreamPort() const noexcept { return m_streamPort; }
        inline void SetStreamPort(uint16_t port) noexcept { m_streamPort = port; }

        // -- Public IP --
        inline const std::string& GetPublicIp() const noexcept { return m_publicIp; }
        inline void SetPublicIp(const std::string& ip) noexcept { m_publicIp = ip; }

        // -- Public/external UDP port (NodePort remap, e.g. bind 47998 -> public 31998) --
        inline uint16_t GetPublicPort() const noexcept { return m_publicPort; }
        inline void SetPublicPort(uint16_t port) noexcept { m_publicPort = port; }

        // -- ICE transport policy --
        enum class IceTransportPolicy { ALL, RELAY, NO_HOST };

        inline IceTransportPolicy GetIceTransportPolicy() const noexcept { return m_iceTransportPolicy; }
        inline void SetIceTransportPolicy(IceTransportPolicy policy) noexcept { m_iceTransportPolicy = policy; }
        inline void SetIceTransportPolicyFromString(const std::string& policy) noexcept
        {
            if (policy == "relay") m_iceTransportPolicy = IceTransportPolicy::RELAY;
            else if (policy == "nohost" || policy == "no_host") m_iceTransportPolicy = IceTransportPolicy::NO_HOST;
            else m_iceTransportPolicy = IceTransportPolicy::ALL;
        }

        // -- Max concurrent sessions --
        inline uint32_t GetMaxSessions() const noexcept { return m_maxSessions; }
        inline void SetMaxSessions(uint32_t max) noexcept { m_maxSessions = max; }

        // -- Dynamic resize --
        inline bool GetAllowDynamicResize() const noexcept { return m_allowDynamicResize; }
        inline void SetAllowDynamicResize(bool allow) noexcept { m_allowDynamicResize = allow; }

        // -- Exit after disconnect --
        inline bool GetExitAfterDisconnect() const noexcept { return m_exitAfterDisconnect; }
        inline void SetExitAfterDisconnect(bool exit) noexcept { m_exitAfterDisconnect = exit; }

        // -- Session identity --
        // The session this worker was launched to serve. Used to bind stream
        // tickets and to identify the worker to the signaling gateway.
        inline const std::string& GetSessionId() const noexcept { return m_sessionId; }
        inline void SetSessionId(const std::string& id) noexcept { m_sessionId = id; }

        // -- Direct-mode ticket secret --
        // Shared secret used to verify the browser's per-session ticket on the
        // embedded signaling server's WebSocket upgrade. Empty disables
        // verification (development only).
        inline const std::string& GetTicketSecret() const noexcept { return m_ticketSecret; }
        inline void SetTicketSecret(const std::string& secret) noexcept { m_ticketSecret = secret; }

        // Service-to-service bearer token required by the mutating
        // /v1/streaming/creds and /endsession endpoints.
        inline const std::string& GetControlToken() const noexcept { return m_controlToken; }
        inline void SetControlToken(const std::string& token) noexcept { m_controlToken = token; }

        // -- Centralized signaling gateway (production) --
        // When both the URL and worker token are set, the worker dials the
        // regional gateway outbound instead of listening for inbound signaling.
        inline const std::string& GetGatewayUrl() const noexcept { return m_gatewayUrl; }
        inline void SetGatewayUrl(const std::string& url) noexcept { m_gatewayUrl = url; }

        inline const std::string& GetWorkerToken() const noexcept { return m_workerToken; }
        inline void SetWorkerToken(const std::string& token) noexcept { m_workerToken = token; }

        inline bool UseCentralizedSignaling() const noexcept
        {
            return !m_gatewayUrl.empty() && !m_workerToken.empty();
        }

        inline const std::string& GetRegion() const noexcept { return m_region; }
        inline void SetRegion(const std::string& region) noexcept { m_region = region; }

        inline const std::string& GetVmId() const noexcept { return m_vmId; }
        inline void SetVmId(const std::string& id) noexcept { m_vmId = id; }

        inline const std::string& GetHostId() const noexcept { return m_hostId; }
        inline void SetHostId(const std::string& id) noexcept { m_hostId = id; }

    private:
        uint16_t    m_signalingPort     = 49100;
        std::string m_signalingPath     = "/ws";
        uint16_t    m_controlPort       = 8080;
        uint16_t    m_streamPort        = 47999;
        std::string m_publicIp;
        uint16_t    m_publicPort        = 0;
        IceTransportPolicy m_iceTransportPolicy = IceTransportPolicy::ALL;
        std::vector<IceServer> m_iceServers;
        std::string m_videoCodec        = "H264";
        int32_t     m_width             = 1920;
        int32_t     m_height            = 1080;
        float       m_targetFPS         = 60.0f;
        uint32_t    m_targetBitrate     = 10000000;
        std::string m_audioCodec        = "opus";
        uint16_t    m_minMediaPort      = 47998;
        uint16_t    m_maxMediaPort      = 48020;
        uint32_t    m_maxSessions       = 1;
        bool        m_allowDynamicResize = false;
        bool        m_exitAfterDisconnect = false;
        std::string m_sessionId;
        std::string m_ticketSecret;
        std::string m_controlToken;
        std::string m_gatewayUrl;
        std::string m_workerToken;
        std::string m_region;
        std::string m_vmId;
        std::string m_hostId;
    };

} // namespace nsdk::transport_webrtc

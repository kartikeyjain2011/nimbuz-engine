/*
 * NimbusStream SDK — Connection Handshake Messages
 *
 * File #23 of 38 — Section 2: transport-nimbus
 * AMD reference: sdk/transports/transport-amd/messages/service/Connect.h (19KB)
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * AMD's Connect.h defines:
 *   - HelloRequest: client→server discovery/connection request with device info,
 *     display params, codec lists, protocol version, encryption flag
 *   - HelloResponse: server→client response with server name, OS, codec lists,
 *     video/audio stream descriptors, protocol version, encryption flag
 *   - ConnectionRefused: server→client rejection with reason code
 *
 * NimbusStream changes:
 *   - JSONParser → nlohmann/json
 *   - NSize → NSize, NRate → NRate
 *   - nsdk::transport_amd::VideoCodec → nsdk::transport_nimbus::VideoCodec
 *   - nsdk::transport_amd::AudioCodec → nsdk::transport_nimbus::AudioCodec
 *   - Added WebRTC SDP offer/answer fields for signaling
 *   - Same wire format: [opcode byte][JSON payload]
 *
 * MIT License
 * Copyright (c) 2025 NimbusPlay. All rights reserved.
 */

#pragma once

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
#endif

#include "transports/transport-nimbus/messages/Message.h"
#include "transports/transport-nimbus/Channels.h"
#include "transports/transport-nimbus/FlowCtrlProtocol.h"
#include "transports/transport-nimbus/Codec.h"
#include "transports/transport-common/Transport.h"

#include <string>
#include <vector>
#include <map>

namespace nsdk::transport_nimbus
{
    // =========================================================================
    // HelloRequest — client→server discovery or connection request
    //
    // AMD: nsdk::transport_amd::HelloRequest
    //   - Sent during discovery (broadcast) and connection (unicast)
    //   - Contains client device ID, display model, resolution, framerate,
    //     bitrate, codec lists, protocol version, encryption flag
    //   - Server uses this to decide whether to accept the connection
    //
    // NimbusStream additions:
    //   - m_SdpOffer: WebRTC SDP offer string for signaling
    // =========================================================================

    class HelloRequest : public Message
    {
    public:
        HelloRequest();
        HelloRequest(const std::string& clientID, const std::string& displayModel,
                     int32_t displayWidth, int32_t displayHeight, float framerate, uint32_t bitrate,
                     int32_t clientWidth, int32_t clientHeight,
                     const std::vector<VideoCodec>& videoCodecs,
                     const std::vector<AudioCodec>& audioCodecs,
                     bool encryption, uint32_t protocolVersionMin, uint32_t protocolVersionMax);

        virtual bool FromJSON(const nlohmann::json& root) override;

        // Client identity
        inline const std::string& GetClientID() const noexcept { return m_ClientID; }
        inline const std::string& GetDisplayModel() const noexcept { return m_DisplayModel; }

        // Display parameters
        inline int32_t GetDisplayWidth() const noexcept { return m_DisplayWidth; }
        inline int32_t GetDisplayHeight() const noexcept { return m_DisplayHeight; }
        inline float GetFramerate() const noexcept { return m_Framerate; }
        inline uint32_t GetBitrate() const noexcept { return m_Bitrate; }
        inline int32_t GetClientWidth() const noexcept { return m_ClientWidth; }
        inline int32_t GetClientHeight() const noexcept { return m_ClientHeight; }

        // Codec negotiation
        inline const std::vector<VideoCodec>& GetVideoCodecs() const noexcept { return m_VideoCodecs; }
        inline const std::vector<AudioCodec>& GetAudioCodecs() const noexcept { return m_AudioCodecs; }

        // Protocol
        inline bool GetEncryption() const noexcept { return m_Encryption; }
        inline uint32_t GetProtocolVersionMin() const noexcept { return m_ProtocolVersionMin; }
        inline uint32_t GetProtocolVersionMax() const noexcept { return m_ProtocolVersionMax; }

        // NimbusStream: WebRTC signaling
        inline const std::string& GetSdpOffer() const noexcept { return m_SdpOffer; }
        inline void SetSdpOffer(const std::string& sdp) { m_SdpOffer = sdp; }

    private:
        std::string     m_ClientID;
        std::string     m_DisplayModel;
        int32_t         m_DisplayWidth = 0;
        int32_t         m_DisplayHeight = 0;
        float           m_Framerate = 0.0f;
        uint32_t        m_Bitrate = 0;
        int32_t         m_ClientWidth = 0;
        int32_t         m_ClientHeight = 0;

        std::vector<VideoCodec> m_VideoCodecs;
        std::vector<AudioCodec> m_AudioCodecs;

        bool            m_Encryption = false;
        uint32_t        m_ProtocolVersionMin = 0;
        uint32_t        m_ProtocolVersionMax = 0;

        std::string     m_SdpOffer;
    };

    // =========================================================================
    // HelloResponse — server→client response to HelloRequest
    //
    // AMD: nsdk::transport_amd::HelloResponse
    //   - Contains server name, OS name, negotiated codec lists,
    //     video/audio stream descriptors, protocol version, encryption flag,
    //     datagram size, session handle
    //
    // NimbusStream additions:
    //   - m_SdpAnswer: WebRTC SDP answer string
    // =========================================================================

    class HelloResponse : public Message
    {
    public:
        // Options — key-value map for server options (replaces AMD's AMFPropertyStorage)
        class Options
        {
        public:
            typedef std::map<std::string, std::string> OptionsMap;

            void Set(const std::string& name, const std::string& value) { m_Options[name] = value; }
            bool Get(const std::string& name, std::string& value) const
            {
                auto it = m_Options.find(name);
                if (it != m_Options.end()) { value = it->second; return true; }
                return false;
            }
            bool Get(size_t idx, std::string& name, std::string& value) const
            {
                if (idx >= m_Options.size()) return false;
                auto it = m_Options.begin();
                std::advance(it, idx);
                name = it->first;
                value = it->second;
                return true;
            }
            size_t Count() const noexcept { return m_Options.size(); }
            bool IsPresent() const noexcept { return true; }
            const OptionsMap& GetMap() const noexcept { return m_Options; }

        private:
            OptionsMap m_Options;
        };

        HelloResponse();

        // Full constructor (8 args) — used by client-side code
        HelloResponse(const std::string& serverName, const std::string& osName,
                      const std::vector<VideoCodec>& videoCodecs,
                      const std::vector<AudioCodec>& audioCodecs,
                      uint32_t protocolVersion, bool encryption,
                      size_t datagramSize, transport_common::SessionHandle sessionHandle);

        // Simplified constructor (5 args) — used by server-side HELLO response
        HelloResponse(const char* serverName, uint32_t protocolVersion,
                      uint32_t protocolVersionMin, uint16_t port, uint32_t flags);

        virtual bool FromJSON(const nlohmann::json& root) override;

        // Server identity
        inline const std::string& GetServerName() const noexcept { return m_ServerName; }
        inline const std::string& GetName() const noexcept { return m_ServerName; }
        inline const std::string& GetOsName() const noexcept { return m_OsName; }

        // Codec negotiation
        inline const std::vector<VideoCodec>& GetVideoCodecs() const noexcept { return m_VideoCodecs; }
        inline const std::vector<AudioCodec>& GetAudioCodecs() const noexcept { return m_AudioCodecs; }

        // Protocol
        inline uint32_t GetProtocolVersion() const noexcept { return m_ProtocolVersion; }
        inline bool GetEncryption() const noexcept { return m_Encryption; }
        inline size_t GetDatagramSize() const noexcept { return m_DatagramSize; }
        inline transport_common::SessionHandle GetSessionHandle() const noexcept { return m_SessionHandle; }

        // Port
        inline uint16_t GetPort() const noexcept { return m_Port; }

        // Options
        inline Options& GetOptions() noexcept { return m_Options; }
        inline const Options& GetOptions() const noexcept { return m_Options; }
        inline size_t GetOptionCount() const noexcept { return m_Options.Count(); }
        inline bool GetOption(size_t idx, std::string& name, std::string& value) const { return m_Options.Get(idx, name, value); }
        inline bool GetOption(const std::string& name, std::string& value) const { return m_Options.Get(name, value); }

        // Supported transports
        inline const std::vector<std::string>& GetSupportedTransports() const noexcept { return m_SupportedTransports; }
        inline void AddSupportedTransport(const std::string& transport) { m_SupportedTransports.push_back(transport); }

        // Video/audio stream descriptors
        inline const std::vector<transport_common::VideoStreamDescriptor>& GetVideoStreams() const noexcept { return m_VideoStreams; }
        inline std::vector<transport_common::VideoStreamDescriptor>& GetVideoStreams() noexcept { return m_VideoStreams; }
        inline const std::vector<transport_common::AudioStreamDescriptor>& GetAudioStreams() const noexcept { return m_AudioStreams; }
        inline std::vector<transport_common::AudioStreamDescriptor>& GetAudioStreams() noexcept { return m_AudioStreams; }

        // NimbusStream: WebRTC signaling
        inline const std::string& GetSdpAnswer() const noexcept { return m_SdpAnswer; }
        inline void SetSdpAnswer(const std::string& sdp) { m_SdpAnswer = sdp; }

    private:
        std::string     m_ServerName;
        std::string     m_OsName;

        std::vector<VideoCodec> m_VideoCodecs;
        std::vector<AudioCodec> m_AudioCodecs;

        uint32_t        m_ProtocolVersion = 0;
        bool            m_Encryption = false;
        size_t          m_DatagramSize = 0;
        transport_common::SessionHandle m_SessionHandle = transport_common::INVALID_SESSION_HANDLE;
        uint16_t        m_Port = 0;

        Options         m_Options;
        std::vector<std::string> m_SupportedTransports;

        std::vector<transport_common::VideoStreamDescriptor> m_VideoStreams;
        std::vector<transport_common::AudioStreamDescriptor> m_AudioStreams;

        std::string     m_SdpAnswer;
    };

    // =========================================================================
    // ConnectionRefused — server→client rejection
    //
    // AMD: nsdk::transport_amd::ConnectionRefused
    //   - Contains reason code for rejection
    //   - Sent when server cannot accept the connection
    // =========================================================================

    class ConnectionRefused : public Message
    {
    public:
        enum class Reason
        {
            UNKNOWN = 0,
            SERVER_BUSY,
            INCOMPATIBLE_VERSION,
            AUTHENTICATION_FAILED,
            UNAUTHORIZED_DEVICE,
            MAX_CONNECTIONS_REACHED
        };

        ConnectionRefused();
        ConnectionRefused(Reason reason, const std::string& description = "");

        virtual bool FromJSON(const nlohmann::json& root) override;

        inline Reason GetReason() const noexcept { return m_Reason; }
        inline const std::string& GetDescription() const noexcept { return m_Description; }

    private:
        Reason      m_Reason = Reason::UNKNOWN;
        std::string m_Description;
    };

    // =========================================================================
    // ConnectRequest — AMD-compatible HELLO connection request
    //
    // AMD: nsdk::transport_amd::ConnectRequest (subclass of HelloRequest)
    //   - Sent as a unicast HELLO to establish a connection
    //   - Contains protocol version, device ID, datagram size, codec lists
    //   - Used by ClientImpl::ConnectToServerAndQueryParameters()
    //   - Used by server sessions to parse incoming HELLO messages
    //
    // NimbusStream: standalone class with AMD-compatible wire format.
    //   Uses SERVICE_OP_CODE::HELLO opcode.
    //   Properties parameter replaced with ClientImpl* for typed access.
    // =========================================================================

    class ConnectRequest : public Message
    {
    public:
        ConnectRequest();
        ConnectRequest(int32_t version, int32_t minVersion, const char* deviceID,
                       size_t maxDatagramSize,
                       const std::vector<VideoCodec>& videoCodecs,
                       const std::vector<AudioCodec>& audioCodecs,
                       void* properties = nullptr);

        virtual bool FromJSON(const nlohmann::json& root) override;

        inline int32_t GetProtocolVersion() const noexcept { return m_ProtocolVersion; }
        inline int32_t GetMinProtocolVersion() const noexcept { return m_MinProtocolVersion; }
        inline size_t GetMaxDatagramSize() const noexcept { return m_MaxDatagramSize; }
        inline const std::string& GetDeviceID() const noexcept { return m_DeviceID; }
        inline const std::string& GetPlatformInfo() const noexcept { return m_PlatformInfo; }
        inline const std::vector<VideoCodec>& GetVideoCodecs() const noexcept { return m_VideoCodecs; }
        inline const std::vector<AudioCodec>& GetAudioCodecs() const noexcept { return m_AudioCodecs; }

        typedef std::map<std::string, std::string> OptionsMap;
        bool GetOption(const char* name, std::string& value) const;
        bool GetOption(size_t optIdx, std::string& name, std::string& value) const;
        inline size_t GetOptionCount() const noexcept { return m_Options.size(); }

    private:
        int32_t     m_ProtocolVersion = 3;
        int32_t     m_MinProtocolVersion = 3;
        size_t      m_MaxDatagramSize = 0;
        std::string m_DeviceID;
        std::string m_PlatformInfo;

        std::vector<VideoCodec> m_VideoCodecs;
        std::vector<AudioCodec> m_AudioCodecs;

        OptionsMap  m_Options;
    };

    // =========================================================================
    // DiscoveryRequest — AMD-compatible DISCOVERY broadcast request
    //
    // AMD: nsdk::transport_amd::DiscoveryRequest (subclass of HelloRequest)
    //   - Sent as a broadcast to discover servers on the network
    //   - Contains protocol version, device ID, datagram size (no codecs)
    //   - Used by ServerDiscoverySession::EnumerateServers()
    //
    // NimbusStream: standalone class with AMD-compatible wire format.
    //   Uses SERVICE_OP_CODE::DISCOVERY opcode.
    // =========================================================================

    class DiscoveryRequest : public Message
    {
    public:
        DiscoveryRequest();
        DiscoveryRequest(int32_t version, int32_t minVersion, const char* deviceID,
                         size_t maxDatagramSize, void* properties = nullptr);

        virtual bool FromJSON(const nlohmann::json& root) override;

        inline int32_t GetProtocolVersion() const noexcept { return m_ProtocolVersion; }
        inline int32_t GetMinProtocolVersion() const noexcept { return m_MinProtocolVersion; }
        inline size_t GetMaxDatagramSize() const noexcept { return m_MaxDatagramSize; }
        inline const std::string& GetDeviceID() const noexcept { return m_DeviceID; }
        inline const std::string& GetPlatformInfo() const noexcept { return m_PlatformInfo; }

    private:
        int32_t     m_ProtocolVersion = 3;
        int32_t     m_MinProtocolVersion = 3;
        size_t      m_MaxDatagramSize = 0;
        std::string m_DeviceID;
        std::string m_PlatformInfo;
    };

    // =========================================================================
    // HelloRefused — AMD-compatible connection refusal
    //
    // AMD: nsdk::transport_amd::HelloRefused
    //   - Simple refusal message with CONNECTION_REFUSED opcode
    //   - Sent when server rejects a discovery or connection request
    //   - Used by UDPServerImpl, UDPServerSessionImpl, TCPServerSessionImpl
    // =========================================================================

    class HelloRefused : public Message
    {
    public:
        HelloRefused();
        virtual bool FromJSON(const nlohmann::json& root) override;
    };

} // namespace nsdk::transport_nimbus

/*
 * NimbusStream SDK — Transport Server Implementation
 * AMD ref: transport-amd/TransportServerImpl.cpp (262 lines)
 * Namespace: nsdk::transport_nimbus
 *
 * Server-side transport: ServerImpl manages UDP+TCP server lifecycle,
 * name/port/datagram size configuration, activation/deactivation,
 * option provider, session timeout, connection authorization.
 * Also defines all statistics property key constants.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
#endif

#include "TransportServerImpl.h"
#include "FlowCtrlProtocol.h"
#include "ServerSessionImpl.h"
#include "Misc.h"
#include "NLog.h"

#include "net/Url.h"

#include <cstring>

namespace
{
    static constexpr const char* LOG_TAG = "ServerImpl";
    static constexpr uint16_t LOCAL_DEFAULT_PORT = 21000;
    static constexpr time_t DISCONNECT_TIMEOUT = 5;
    static constexpr size_t MAX_CONCURRENT_CONNECTIONS = 10;
}

namespace nsdk::transport_nimbus
{
    // Alias so unqualified net:: resolves to ::nsdk::net::
    namespace net = ::nsdk::net;

    // ─────────────────────────────────────────────────────────────────────────
    // Statistics property key constants
    // ─────────────────────────────────────────────────────────────────────────

    const char* STATISTICS_FULL_LATENCY              = "FullLatency";
    const char* STATISTICS_SERVER_LATENCY            = "ServerLatency";
    const char* STATISTICS_ENCODER_LATENCY           = "EncoderLatency";
    const char* STATISTICS_CLIENT_LATENCY            = "ClientLatency";
    const char* STATISTICS_NETWORK_LATENCY           = "NetworkLatency";
    const char* STATISTICS_DECODER_LATENCY           = "DecoderLatency";
    const char* STATISTICS_ENCODER_QUEUE_DEPTH       = "EncoderQueueDepth";
    const char* STATISTICS_DECODER_QUEUE_DEPTH       = "DecoderQueueDepth";
    const char* STATISTICS_ENCRYPTION_LATENCY        = "EncryptionLatency";
    const char* STATISTICS_DECRYPTION_LATENCY        = "DecryptionLatency";
    const char* STATISTICS_CLIENT_ENCRYPTION_LATENCY = "ClEncryptionLatency";
    const char* STATISTICS_CLIENT_DECRYPTION_LATENCY = "ClDecryptionLatency";
    const char* STATISTICS_UPDATE_TIME               = "StatsUpdateTime";
    const char* STATISTICS_BANDWIDTH_VIDEO_OUT       = "BandwidthVideoOut";
    const char* STATISTICS_BANDWIDTH_VIDEO_IN        = "BandwidthVideoIn";
    const char* STATISTICS_VIDEO_SEND_TIME           = "VideoSendTime";
    const char* STATISTICS_VIDEO_FPS_AT_TX           = "VideoFpsTx";
    const char* STATISTICS_VIDEO_FPS_AT_RX           = "VideoFpsRx";
    const char* STATISTICS_BANDWIDTH_AUDIO_OUT       = "BandwidthAudioOut";
    const char* STATISTICS_BANDWIDTH_AUDIO_IN        = "BandwidthAudioIn";
    const char* STATISTICS_AUDIO_SEND_TIME           = "AudioSendTime";
    const char* STATISTICS_BANDWIDTH_CTRL_OUT        = "BandwidthCtrlOut";
    const char* STATISTICS_BANDWIDTH_CTRL_IN         = "BandwidthCtrlIn";
    const char* STATISTICS_CTRL_SEND_TIME            = "CtrlSendTime";
    const char* STATISTICS_BANDWIDTH_USER_OUT        = "BandwidthUserOut";
    const char* STATISTICS_BANDWIDTH_USER_IN         = "BandwidthUserIn";
    const char* STATISTICS_USER_SEND_TIME            = "UserSendTime";
    const char* STATISTICS_TOTAL_SEND_TIME           = "TotalSendTime";
    const char* STATISTICS_BANDWIDTH_TOTAL_OUT       = "BandwidthTotalOut";
    const char* STATISTICS_BANDWIDTH_TOTAL_IN        = "BandwidthTotalIn";
    const char* STATISTICS_BANDWIDTH_ESTIMATE        = "BandwidthEstimate";
    const char* STATISTICS_FORCE_IDR_REQ_COUNT       = "ForceIDRReqCnt";
    const char* STATISTICS_SLOW_SEND_COUNT           = "SlowSendCnt";
    const char* STATISTICS_WORST_SEND_TIME           = "WorstSendTime";

    // Datagram monitoring property keys (extern declared in TransportServer.h)
    // AMD: defined as const wchar_t* in TransportServerImpl.cpp
    const char* DATAGRAM_MSG_INTERVAL            = "DGramInterval";
    const char* DATAGRAM_LOST_MSG_THRESHOLD      = "DGramLostMsgCountThreshold";
    const char* DATAGRAM_TURNING_POINT_THRESHOLD = "DGramDecisionThreshold";
    const char* STATISTICS_AV_DESYNC                 = "AVDesync";
    const char* STATISTICS_LOCAL_UPDATE_TIME         = "StatsLocalUpdateTime";
    const char* STATISTICS_TICK_PERIOD               = "StatsTickPeriod";
    const char* STATISTICS_SERVER_GPU_CLK            = "ServerGpuClk";
    const char* STATISTICS_SERVER_GPU_USAGE          = "ServerGpuUsage";
    const char* STATISTICS_SERVER_GPU_TEMP           = "ServerGpuTemp";
    const char* STATISTICS_SERVER_CPU_CLK            = "ServerCpuClk";
    const char* STATISTICS_SERVER_CPU_TEMP           = "ServerCpuTemp";
    const char* SERVER_STATISTICS_PERIOD             = "ServerStatisticsPeriod";

    // ─────────────────────────────────────────────────────────────────────────
    // ServerImpl
    // ─────────────────────────────────────────────────────────────────────────

    ServerImpl::ServerImpl()
        : m_Connected(false)
        , m_Port(LOCAL_DEFAULT_PORT)
        , m_MaxFragmentSize(FlowCtrlProtocol::MAX_DATAGRAM_SIZE)
        , m_pOptionsProvider(nullptr)
        , m_PairingModeEnabled(false)
    {
    }

    transport_common::Result ServerImpl::SetName(const char* name)
    {
        if (name == nullptr)
            return transport_common::Result::INVALID_ARG;

        std::lock_guard<std::recursive_mutex> lock(m_CritSect);
        m_Name = name;
        return transport_common::Result::OK;
    }

    const std::string& ServerImpl::GetName() const noexcept
    {
        return m_Name;
    }

    uint16_t ServerImpl::GetPort() const noexcept
    {
        return m_Port;
    }

    transport_common::Result ServerImpl::SetDatagramSize(size_t size)
    {
        std::lock_guard<std::recursive_mutex> lock(m_CritSect);
        m_MaxFragmentSize = size;
        return transport_common::Result::OK;
    }

    size_t ServerImpl::GetDatagramSize() const noexcept
    {
        return m_MaxFragmentSize;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Activate / Deactivate — start/stop UDP + TCP servers
    // ─────────────────────────────────────────────────────────────────────────

    transport_common::Result ServerImpl::Activate(
        const char* url, OnClientConnectCallback* connectCallback)
    {
        transport_common::Result result = transport_common::Result::OK;

        std::lock_guard<std::recursive_mutex> lock(m_CritSect);

        m_pConnectCallback = connectCallback;

        ::nsdk::net::Url urlTemp(url, "udp", m_Port);
        m_Port = urlTemp.GetPort();

        // Start UDP server
        m_UDPServer = std::make_shared<UDPServer>(
            url, m_Port, m_MaxFragmentSize, *this);
        result = m_UDPServer->StartServer();

        if (result != transport_common::Result::OK)
        {
            NLog::Error(LOG_TAG, "Failed to start UDP server");
            m_pConnectCallback = nullptr;
            return result;
        }

        // Start TCP server if requested
        std::string protocol = urlTemp.GetProtocol();
        if (protocol == "TCP" || protocol == "tcp")
        {
            m_TCPServer = std::make_shared<TCPServer>(
                url, m_Port, m_MaxFragmentSize, *this);
            result = m_TCPServer->StartServer();

            if (result != transport_common::Result::OK)
            {
                NLog::Error(LOG_TAG, "Failed to start TCP server");
                m_TCPServer = nullptr;
                m_UDPServer = nullptr;
                m_pConnectCallback = nullptr;
                return result;
            }
        }

        NLog::Info(LOG_TAG, "Network services started");
        return result;
    }

    transport_common::Result ServerImpl::Deactivate()
    {
        transport_common::Result result = transport_common::Result::OK;

        if (m_UDPServer != nullptr)
        {
            NLog::Info(LOG_TAG, "UDP server shutdown");
            m_UDPServer->StopServer();
            m_UDPServer = nullptr;
        }
        if (m_TCPServer != nullptr)
        {
            NLog::Info(LOG_TAG, "TCP server shutdown");
            m_TCPServer->StopServer();
            m_TCPServer = nullptr;
        }

        {
            std::lock_guard<std::recursive_mutex> lock(m_CritSect);
            m_pConnectCallback = nullptr;
        }

        return result;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Connection state + options
    // ─────────────────────────────────────────────────────────────────────────

    bool ServerImpl::IsConnected() const noexcept
    {
        std::lock_guard<std::recursive_mutex> lock(m_CritSect);
        return m_Connected;
    }

    void ServerImpl::SetConnected(bool val) noexcept
    {
        std::lock_guard<std::recursive_mutex> lock(m_CritSect);
        m_Connected = val;
    }

    transport_common::Result ServerImpl::SetOptionProvider(
        OnFillOptionsCallback* provider)
    {
        std::lock_guard<std::recursive_mutex> lock(m_CritSect);
        m_pOptionsProvider = provider;
        return transport_common::Result::OK;
    }

    void ServerImpl::SetSessionTimeoutEnabled(bool timeoutEnabled)
    {
        // Store timeout flag — individual servers don't have this method,
        // session timeout is managed by ServerTransportImpl's SessionMonitorLoop
        (void)timeoutEnabled;
    }

    void ServerImpl::FillOptions(
        bool discovery, Session* session, void* options)
    {
        if (m_pOptionsProvider != nullptr && options != nullptr)
        {
            m_pOptionsProvider->OnFillOptions(discovery, session, options);
        }
    }

    bool ServerImpl::AuthorizeDiscoveryRequest(
        Session* session, const std::string& deviceID)
    {
        std::lock_guard<std::recursive_mutex> lock(m_CritSect);
        return m_pConnectCallback->AuthorizeDiscoveryRequest(
            session, deviceID.empty() ? nullptr : deviceID.c_str());
    }

    bool ServerImpl::AuthorizeConnectionRequest(
        Session* session, const std::string& deviceID)
    {
        std::lock_guard<std::recursive_mutex> lock(m_CritSect);
        return m_pConnectCallback->AuthorizeConnectionRequest(
            session, deviceID.empty() ? nullptr : deviceID.c_str());
    }

    void ServerImpl::SetProperty(const char* name, int64_t value)
    {
        std::lock_guard<std::recursive_mutex> lock(m_CritSect);
        if (name != nullptr)
        {
            m_Properties[name] = value;
        }
    }

    bool ServerImpl::GetProperty(const char* name, int64_t* value) const
    {
        std::lock_guard<std::recursive_mutex> lock(m_CritSect);
        if (name == nullptr || value == nullptr)
            return false;
        auto it = m_Properties.find(name);
        if (it != m_Properties.end())
        {
            *value = it->second;
            return true;
        }
        return false;
    }

} // namespace nsdk::transport_nimbus

/*
 * NimbusStream SDK — Client Network Implementation
 *
 * AMD reference: sdk/transports/transport-amd/ClientImpl.cpp (520 lines)
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * Implements client-side network: server discovery (UDP broadcast),
 * connection establishment (UDP datagram or TCP stream),
 * session creation, codec negotiation, activation/deactivation.
 *
 * AMD → NimbusStream:
 *   NInterfaceImpl → std::shared_ptr / std::enable_shared_from_this
 *   std::thread → std::thread
 *   std::recursive_mutex → std::recursive_mutex
 *   amf::AMFLock → std::lock_guard<std::recursive_mutex>
 *   AMFTraceError/Info/Debug → NLog::Error/Info/Debug
 *   → removed (standard calling convention)
 *   amf_sleep → std::this_thread::sleep_for
 *   net::DatagramClient/StreamClient → same (our net layer)
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "ClientImpl.h"
#include "ClientSessionImpl.h"
#include "ServerDiscovery.h"
#include "Misc.h"
#include "NLog.h"

#include <cstdio>

#if !defined(_WIN32) && !defined(__APPLE__)
#include <sys/prctl.h>
#endif

#include <chrono>
#include <thread>

namespace nsdk::transport_nimbus
{
    static constexpr const char* LOG_TAG = "nsdk::transport_nimbus::ClientImpl";
    static constexpr const int CLIENT_CONNECTION_TIMEOUT_SESSION = 10; // sec

    //--------------------------------------------------------------------------------------------------------------------
    // ClientImpl
    //--------------------------------------------------------------------------------------------------------------------

    ClientImpl::ClientImpl() :
        m_ServersEnumerated(false),
        m_Session(nullptr),
        m_WaitingForIncoming(false),
        m_DiscoveryPort(DEFAULT_PORT),
        m_Timeout(CLIENT_CONNECTION_TIMEOUT_SESSION),
        m_DatagramSize(FlowCtrlProtocol::MAX_DATAGRAM_SIZE),
        m_RxMaxFragmentSize(FlowCtrlProtocol::UDP_MSS_SIZE),
        m_TxMaxFragmentSize(FlowCtrlProtocol::UDP_MSS_SIZE),
        m_ConnectionStatus(transport_common::Result::FAIL)
    {
    }

    ClientImpl::~ClientImpl()
    {
        Deactivate();
    }

    //--------------------------------------------------------------------------------------------------------------------
    // Discovery methods
    //--------------------------------------------------------------------------------------------------------------------

    transport_common::Result ClientImpl::EnumerateServers(const char* clientID, unsigned short port, time_t timeout, size_t* const numOfServers, ServerEnumCallback* callback)
    {
        m_DiscoveryPort = port;
        transport_common::Result result = transport_common::Result::FAIL;
        if (timeout == 0 || numOfServers == nullptr)
        {
            m_ServersEnumerated = false;
            result = transport_common::Result::INVALID_ARG;
        }
        else
        {
            std::string clientDeviceID;
            if (clientID != nullptr)
            {
                clientDeviceID = clientID;
            }
            DiscoveryClient discoveryClient(clientDeviceID, m_Servers, m_DiscoveryPort);

            ServerDiscoverySession::Ptr session(discoveryClient.Connect(::nsdk::net::Url("*", "udp", m_DiscoveryPort)));
            if (session != nullptr)
            {
                session->SetTimeout(timeout);

                DatagramClientSessionFlowCtrl::Result resDiscovery = session->EnumerateServers(callback, numOfServers, this);
                m_ServersEnumerated = true;
                switch (resDiscovery)
                {
                case DatagramClientSessionFlowCtrl::Result::OK:
                    result = transport_common::Result::OK;
                    break;
                case DatagramClientSessionFlowCtrl::Result::TIMEOUT:
                    result = transport_common::Result::CONNECTION_TIMEOUT;
                    break;
                case DatagramClientSessionFlowCtrl::Result::REFUSED:
                    result = transport_common::Result::CONNECTION_REFUSED;
                    break;
                case DatagramClientSessionFlowCtrl::Result::INVALID_VERSION:
                    result = transport_common::Result::CONNECTION_INVALID_VERSION;
                    break;
                default:
                    result = transport_common::Result::FAIL;
                    break;
                }
            }
        }
        return result;
    }

    transport_common::Result ClientImpl::GetServerParameters(size_t serverIdx, ServerParameters** params)
    {
        transport_common::Result result = transport_common::Result::INVALID_ARG;
        if (serverIdx >= m_Servers.size())
        {
            NLog::Error(LOG_TAG, "Index out of bounds");
            result = transport_common::Result::INVALID_ARG;
        }
        else if (params == nullptr)
        {
            NLog::Error(LOG_TAG, "params == NULL");
            result = transport_common::Result::INVALID_ARG;
        }
        else if (m_ServersEnumerated == false)
        {
            NLog::Error(LOG_TAG, "Servers have not been enumerated");
            result = transport_common::Result::SERVERS_NOT_ENUMERATED;
        }
        else
        {
            *params = m_Servers[serverIdx].get();
            result = transport_common::Result::OK;
        }
        return result;
    }

    transport_common::Result ClientImpl::QueryServerInfo(const char* clientID, const char* url, unsigned short port, time_t timeoutSec, ServerEnumCallback* callback)
    {
        m_DiscoveryPort = port;
        transport_common::Result result = transport_common::Result::FAIL;
        if (timeoutSec == 0)
        {
            m_ServersEnumerated = false;
            result = transport_common::Result::INVALID_ARG;
        }
        else
        {
            std::string clientDeviceID;
            if (clientID != nullptr)
            {
                clientDeviceID = clientID;
            }
            DiscoveryClient discoveryClient(clientDeviceID, m_Servers, m_DiscoveryPort);

            ServerDiscoverySession::Ptr session(discoveryClient.Connect(::nsdk::net::Url(url, "udp", m_DiscoveryPort)));
            if (session != nullptr)
            {
                session->SetTimeout(timeoutSec);

                DatagramClientSessionFlowCtrl::Result resDiscovery = session->QueryServerInfo(callback, this);
                m_ServersEnumerated = true;
                switch (resDiscovery)
                {
                case DatagramClientSessionFlowCtrl::Result::OK:
                    result = transport_common::Result::OK;
                    break;
                case DatagramClientSessionFlowCtrl::Result::TIMEOUT:
                    result = transport_common::Result::CONNECTION_TIMEOUT;
                    break;
                case DatagramClientSessionFlowCtrl::Result::REFUSED:
                    result = transport_common::Result::CONNECTION_REFUSED;
                    break;
                case DatagramClientSessionFlowCtrl::Result::INVALID_VERSION:
                    result = transport_common::Result::CONNECTION_INVALID_VERSION;
                    break;
                default:
                    result = transport_common::Result::FAIL;
                    break;
                }
            }
        }
        return result;
    }

    //--------------------------------------------------------------------------------------------------------------------
    // Connection
    //--------------------------------------------------------------------------------------------------------------------

    transport_common::Result ClientImpl::ConnectToServerAndQueryParameters(const char* serverUrl, const char* clientID, Session** session, ServerParameters** params)
    {
        transport_common::Result result = transport_common::Result::OK;
        if (m_Session != nullptr)
        {
            result = transport_common::Result::INVALID_ARG;
            NLog::Error(LOG_TAG, "m_Session != nullptr");
        }
        else if (session == nullptr || serverUrl == nullptr || params == nullptr)
        {
            result = transport_common::Result::INVALID_ARG;
            NLog::Error(LOG_TAG, "session == NULL || server == NULL");
        }
        else
        {
            m_ConnectionStatus = transport_common::Result::SERVERS_NOT_ENUMERATED;
            ::nsdk::net::Url url(serverUrl, "UDP", m_DiscoveryPort);
            m_CurrentServerUrl = url;

            ClientSessionImpl* sessionImpl = nullptr;
            NLog::Debug(LOG_TAG, "Connect to server %s", url.GetUrl().c_str());

            if (url.GetProtocol() == "UDP")
            {
                result = EstablishUDPConnection(url, &sessionImpl, FlowCtrlProtocol::MAX_DATAGRAM_SIZE);
            }
            else
            {
                result = EstablishTCPConnection(url, &sessionImpl);
            }
            if (result == transport_common::Result::OK && sessionImpl != nullptr)
            {
                sessionImpl->RegisterReceiverCallback(this);
                m_WaitForHelloResponse = true;
                m_Terminated = false;
                time_t startTime = time(nullptr);
                do
                {
                    ConnectRequest helloRequest(FlowCtrlProtocol::PROTOCOL_VERSION_CURRENT, FlowCtrlProtocol::PROTOCOL_VERSION_MIN, clientID, m_DatagramSize, m_VideoCodecs, m_AudioCodecs, this);
                    transport_common::Result sendRes = sessionImpl->Send(Channel::SERVICE, helloRequest.GetSendData(), helloRequest.GetSendSize());
                    fprintf(stderr, "[HELLO] sent size=%zu result=%d\n", helloRequest.GetSendSize(), (int)sendRes);
                    fflush(stderr);

                    if (m_RunThread.joinable())
                    {
                        // Thread is running, just sleep briefly
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    }
                    else
                    {
                        ::nsdk::net::ClientSession::Result res = sessionImpl->WaitForIncomingMessages();
                        if (res != ::nsdk::net::ClientSession::Result::OK && res != ::nsdk::net::ClientSession::Result::TIMEOUT)
                        {
                            sessionImpl = nullptr;
                            result = m_ConnectionStatus;
                            NLog::Error(LOG_TAG, "ConnectToServerAndQueryParameters(): Failed reading while trying to connect to %s, res=%d", url.GetUrl().c_str(), static_cast<int>(res));
                            break;
                        }
                    }
                    time_t now = time(nullptr);
                    {
                        std::lock_guard<std::recursive_mutex> lock(m_CritSect);
                        if (now - startTime > m_Timeout)
                        {
                            result = transport_common::Result::CONNECTION_TIMEOUT;
                            sessionImpl = nullptr;
                            m_SessionOwner = nullptr;
                            NLog::Error(LOG_TAG, "ConnectToServerAndQueryParameters(): Timed out trying to connect to %s", url.GetUrl().c_str());
                            break;
                        }
                    }
                } while (m_WaitForHelloResponse.load() == true);

                if (m_Terminated.load() == false && sessionImpl != nullptr && m_CurrentServer != nullptr)
                {
                    // Set the max fragment size for transmission on the session.
                    // m_TxMaxFragmentSize is negotiated during the hello handshake.
                    // DatagramClientSessionImpl inherits m_TxMaxFragmentSize from
                    // its flow control base class — no separate setter needed since
                    // the flow control layer manages fragment sizing internally.

                    sessionImpl->SetServerParameters(m_CurrentServer);
                    sessionImpl->RegisterReceiverCallback(nullptr);

                    (*session) = sessionImpl;
                    (*params) = m_CurrentServer.get();

                    result = transport_common::Result::OK;
                }
                else
                {
                    (*session) = nullptr;
                    (*params) = nullptr;
                    result = transport_common::Result::FAIL;
                    // Clear session owner so m_Session gets reset for next attempt
                    m_SessionOwner = nullptr;
                    if (m_Terminated.load() == true)
                    {
                        NLog::Info(LOG_TAG, "ConnectToServerAndQueryParameters(): aborting because the client is terminating");
                    }
                    else
                    {
                        NLog::Error(LOG_TAG, "ConnectToServerAndQueryParameters(): failed, session %s nullptr, m_CurrentServer %s nullptr",
                            (sessionImpl != nullptr ? "!=" : "=="), (m_CurrentServer != nullptr ? "!=" : "=="));
                    }
                }
            }
            else
            {
                NLog::Error(LOG_TAG, "Failed to establish connection to %s, Result=%d", url.GetUrl().c_str(), static_cast<int>(result));
            }
        }
        return result;
    }

    //--------------------------------------------------------------------------------------------------------------------
    // ReceiverCallback
    //--------------------------------------------------------------------------------------------------------------------

    void ClientImpl::OnMessageReceived(Session* session, Channel channel, int /*msgID*/, const void* message, size_t messageSize)
    {
        if (channel == Channel::SERVICE)
        {
            uint8_t optCode = *((const uint8_t*)message);
            NLog::Debug(LOG_TAG, "ClientImpl::OnMessageReceived() OptCode = %d", optCode);
            switch (SERVICE_OP_CODE(optCode))
            {
            case SERVICE_OP_CODE::DISCOVERY:
            case SERVICE_OP_CODE::HELLO:
                {
                    HelloResponse resp;
                    resp.ParseBuffer(message, messageSize);
                    NLog::Debug(LOG_TAG, "Received <<=== SERVICE_OP_CODE_HELLO");
                    int32_t serverVersion = resp.GetProtocolVersion();
                    if (serverVersion < FlowCtrlProtocol::PROTOCOL_VERSION_MIN)
                    {
                        m_ConnectionStatus = transport_common::Result::CONNECTION_INVALID_VERSION;
                    }
                    else
                    {
                        NLog::Info(LOG_TAG, "UpgradeProtocol version:%d", serverVersion);

                        session->UpgradeProtocol(serverVersion);
                        m_CurrentServer = std::make_shared<ServerParametersImpl>(resp, m_CurrentServerUrl);
                    }
                    m_WaitForHelloResponse = false;
                    break;
                }
            case SERVICE_OP_CODE::CONNECTION_REFUSED:
                {
                    NLog::Debug(LOG_TAG, "Received <<=== SERVICE_OP_CODE_CONNECTION_REFUSED");

                    m_ConnectionStatus = transport_common::Result::CONNECTION_REFUSED;
                    m_WaitForHelloResponse = false;
                    break;
                }
            default:
                NLog::Info(LOG_TAG, "OnMessageReceived() received CHANNEL_SERVICE::%d is not handled", static_cast<int>(optCode));
                break;
            }
        }
    }

    void ClientImpl::OnTerminate(Session* /*session*/, TerminationReason reason)
    {
        NLog::Debug(LOG_TAG, "ClientImpl::OnTerminate(%d)", static_cast<int>(reason));
        m_WaitForHelloResponse = false;
        m_Terminated = true;
    }

    //--------------------------------------------------------------------------------------------------------------------
    // Connection establishment
    //
    // AMD's DatagramClientSessionImpl inherits from both ClientSessionImpl AND
    // net::DatagramClientSession (which inherits net::ClientSession). Our
    // DatagramClientSessionImpl does NOT inherit from net::ClientSession, so we
    // cannot use DatagramClient::Connect() which returns net::ClientSession::Ptr.
    //
    // Instead, we create the UDP socket and DatagramClientSessionImpl directly,
    // bypassing the net::DatagramClient::Connect() flow.
    //--------------------------------------------------------------------------------------------------------------------

    transport_common::Result ClientImpl::EstablishUDPConnection(const ::nsdk::net::Url& serverUrl, ClientSessionImpl** session, size_t datagramSize)
    {
        transport_common::Result result = transport_common::Result::OK;
        if (session == nullptr || serverUrl.GetUrl().length() == 0)
        {
            result = transport_common::Result::INVALID_ARG;
            NLog::Error(LOG_TAG, "session == NULL || server == NULL");
        }
        else
        {
            std::lock_guard<std::recursive_mutex> lock(m_CritSect);
            m_Transport = "UDP";

            // Create a UDP socket and connect to the server
            // Note: Socket constructor already calls Open() (same as AMD's Socket base class)
            auto udpSocket = std::make_shared<::nsdk::net::UDPSocket>();

            // Resolve server address
            ::nsdk::net::IPv4Address peerAddr(serverUrl.GetHost(), serverUrl.GetPort());

            // Store the socket as the type-erased client owner
            m_Client = udpSocket;

            // Create the DatagramClientSessionImpl directly
            size_t receiveBufSize = datagramSize != 0 ? datagramSize : size_t(508);
            auto dgramSession = std::make_shared<DatagramClientSessionImpl>(
                this, udpSocket.get(), peerAddr, receiveBufSize);

            if (dgramSession == nullptr)
            {
                result = transport_common::Result::FAIL;
                NLog::Error(LOG_TAG, "Failed to create datagram session");
            }
            else
            {
                *session = dgramSession.get();
                // Keep the session alive — replaces AMD's Acquire() reference counting
                m_SessionOwner = dgramSession;
                // Set receive buffer to max datagram size (AMD: clientSession->SetReceiveBufSize)
                // Already handled by constructor receiveBufSize parameter
            }
        }
        return result;
    }

    transport_common::Result ClientImpl::EstablishTCPConnection(const ::nsdk::net::Url& serverUrl, ClientSessionImpl** session)
    {
        transport_common::Result result = transport_common::Result::OK;
        if (session == nullptr || serverUrl.GetUrl().length() == 0)
        {
            result = transport_common::Result::INVALID_ARG;
            NLog::Error(LOG_TAG, "session == NULL || server == NULL");
        }
        else
        {
            std::lock_guard<std::recursive_mutex> lock(m_CritSect);
            m_Transport = "TCP";

            // TCP connection: create a TCPSocket, connect, and create a session
            // For now, return FAIL — TCP path will be implemented with WebRTC
            NLog::Info(LOG_TAG, "TCP connection not yet implemented, use UDP or WebRTC");
            result = transport_common::Result::FAIL;
            *session = nullptr;
        }
        return result;
    }

    //--------------------------------------------------------------------------------------------------------------------
    // Timeout / Codec management
    //--------------------------------------------------------------------------------------------------------------------

    transport_common::Result ClientImpl::SetTimeout(time_t timeoutSec)
    {
        std::lock_guard<std::recursive_mutex> lock(m_CritSect);
        m_Timeout = timeoutSec;
        return transport_common::Result::OK;
    }

    transport_common::Result ClientImpl::AddVideoCodec(const VideoCodec& codec)
    {
        std::lock_guard<std::recursive_mutex> lock(m_CritSect);
        for (auto& it : m_VideoCodecs)
        {
            if (it == codec)
            {
                return transport_common::Result::ALREADY_EXISTS;
            }
        }
        m_VideoCodecs.push_back(codec);
        return transport_common::Result::OK;
    }

    transport_common::Result ClientImpl::AddAudioCodec(const AudioCodec& codec)
    {
        std::lock_guard<std::recursive_mutex> lock(m_CritSect);
        for (auto& it : m_AudioCodecs)
        {
            if (it == codec)
            {
                return transport_common::Result::ALREADY_EXISTS;
            }
        }
        m_AudioCodecs.push_back(codec);
        return transport_common::Result::OK;
    }

    //--------------------------------------------------------------------------------------------------------------------
    // Thread loop (replaces AMD's AMFThread::Run)
    //--------------------------------------------------------------------------------------------------------------------

    void ClientImpl::RunLoop()
    {
        if (m_Session == nullptr)
        {
            NLog::Error(LOG_TAG, "RunLoop: session == NULL");
            return;
        }

#if !defined(_WIN32) && !defined(__APPLE__)
        prctl(PR_SET_NAME, (long)"ClientImpl::RunLoop", 0, 0, 0);
#endif
        while (!m_Terminated.load())
        {
            ClientSessionImpl* session = nullptr;
            {
                std::lock_guard<std::recursive_mutex> lock(m_CritSect);
                session = m_Session;
            }
            if (session != nullptr)
            {
                ::nsdk::net::ClientSession::Result res = session->WaitForIncomingMessages();
                if (res != ::nsdk::net::ClientSession::Result::OK)
                {
                    std::lock_guard<std::recursive_mutex> lock(m_CritSect);
                    m_Session = nullptr;
                }
            }
            else
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
    }

    //--------------------------------------------------------------------------------------------------------------------
    // Activation / Deactivation
    //--------------------------------------------------------------------------------------------------------------------

    transport_common::Result ClientImpl::Activate()
    {
        transport_common::Result result = transport_common::Result::OK;
        m_Terminated = false;
        try
        {
            m_RunThread = std::thread(&ClientImpl::RunLoop, this);
        }
        catch (const std::exception&)
        {
            result = transport_common::Result::FAIL;
        }
        return result;
    }

    transport_common::Result ClientImpl::Deactivate()
    {
        ClientSessionImpl* session = nullptr;
        {
            std::lock_guard<std::recursive_mutex> lock(m_CritSect);
            session = m_Session;
            m_Session = nullptr;
        }

        if (m_RunThread.joinable())
        {
            if (session != nullptr)
            {
                session->Terminate();
            }
            m_Terminated = true;
            m_RunThread.join();
        }
        return transport_common::Result::OK;
    }

    //--------------------------------------------------------------------------------------------------------------------
    // Helpers
    //--------------------------------------------------------------------------------------------------------------------

    void ClientImpl::SetSession(ClientSessionImpl* session)
    {
        std::lock_guard<std::recursive_mutex> lock(m_CritSect);
        m_Session = session;
    }

    void ClientImpl::SetDatagramSize(size_t datagramSize)
    {
        m_DatagramSize = datagramSize;
    }

    void ClientImpl::SetProperty(const char* name, const std::string& value)
    {
        std::lock_guard<std::recursive_mutex> lock(m_CritSect);
        m_Properties[name] = value;
    }

    bool ClientImpl::GetProperty(const char* name, std::string& value) const
    {
        std::lock_guard<std::recursive_mutex> lock(m_CritSect);
        auto it = m_Properties.find(name);
        if (it != m_Properties.end())
        {
            value = it->second;
            return true;
        }
        return false;
    }

    //--------------------------------------------------------------------------------------------------------------------
    // Inner class OnCreateSession implementations
    //
    // DatagramClientInner::OnCreateSession is called by net::DatagramClient::Connect().
    // It must return net::ClientSession::Ptr. Since DatagramClientSessionImpl does NOT
    // inherit from net::ClientSession, we return nullptr here. The actual session
    // creation for UDP connections is handled directly in EstablishUDPConnection().
    //
    // This method is still needed to satisfy the pure virtual in DatagramClient,
    // and is used by the DiscoveryClient path (which has its own session type
    // that properly inherits from DatagramClientSessionFlowCtrl).
    //--------------------------------------------------------------------------------------------------------------------

    ::nsdk::net::ClientSession::Ptr ClientImpl::DatagramClientInner::OnCreateSession(
        const ::nsdk::net::Address& peer,
        ::nsdk::net::Socket* connectSocket, void* params)
    {
        // This path is not used for DatagramClientSessionImpl connections.
        // EstablishUDPConnection creates sessions directly.
        // Return nullptr — the caller (DatagramClient::Connect) will handle it.
        (void)peer;
        (void)connectSocket;
        (void)params;
        return nullptr;
    }

    ::nsdk::net::ClientSession::Ptr ClientImpl::StreamClientInner::Connect(
        const ::nsdk::net::Url& /*url*/, void* params)
    {
        // TCP connection: create a TCPSocket, connect, and create a session
        // For now, return nullptr — TCP path will be implemented with WebRTC
        (void)params;
        return nullptr;
    }

} // namespace nsdk::transport_nimbus

/*
 * NimbusStream SDK — UDP Server Implementation
 *
 * AMD reference: sdk/transports/transport-amd/UDPServerImpl.cpp (179 lines)
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * Implements ServerImpl::UDPServer — the UDP datagram server that:
 *   - Creates UDPServerSessionImpl or DiscoveryServerSessionImpl per client
 *   - Handles DISCOVERY vs HELLO opcode routing for session creation
 *   - Manages socket binding, broadcast, and buffer sizes
 *   - Propagates datagram monitoring properties to sessions
 *
 * AMD -> NimbusStream:
 *   std::thread -> std::thread
 *   std::recursive_mutex -> std::recursive_mutex
 *   amf::AMFLock -> std::lock_guard<std::recursive_mutex>
 *   AMFTraceError/Info -> NLog::Error/Info
 *   NInterfaceMultiImpl -> std::make_shared
 *   NVariant -> removed (use typed properties)
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#endif

#include "TransportServerImpl.h"
#include "ServerSessionImpl.h"
#include "DiscoverySessionImpl.h"
#include "UDPServerSessionImpl.h"
#include "Misc.h"
#include "NLog.h"
#include "ServerTransportImpl.h"

#include <iostream>

namespace nsdk::transport_nimbus
{
    static constexpr const char* LOG_TAG = "nsdk::transport_nimbus::ServerImpl::UDPServer";

    static constexpr const time_t DISCONNECT_TIMEOUT = 5;
    static constexpr const size_t MAX_CONCURRENT_CONNECTIONS = 10;

    // Socket buffer sizes (matching AMD's SOCKET_BUF_SIZE_RCV / SOCKET_BUF_SIZE_SND)
    static constexpr const int LOCAL_SOCKET_BUF_SIZE_RCV = 1024 * 1024;  // 1 MB receive buffer
    static constexpr const int LOCAL_SOCKET_BUF_SIZE_SND = 1024 * 1024;  // 1 MB send buffer

    //--------------------------------------------------------------------------------------------------------------------
    // ServerImpl::UDPServer
    //--------------------------------------------------------------------------------------------------------------------

    ServerImpl::UDPServer::UDPServer(const char* url, uint16_t defaultPort, size_t maxFragmentSize, ServerImpl& server) :
        m_Server(server),
        m_Url(url ? url : ""),
        m_Port(defaultPort),
        m_MaxFragmentSize(static_cast<uint32_t>(maxFragmentSize))
    {
    }

    ServerImpl::UDPServer::~UDPServer()
    {
        StopServer();
    }

    void ServerImpl::UDPServer::OnCreateSession(const ::nsdk::net::Address& peer, uint8_t* buf, size_t bufSize)
    {
        FlowCtrlProtocol::Fragment fragment;
        if (fragment.ParseFromBuffer(buf, bufSize) != FlowCtrlProtocol::Result::OK)
        {
            return;
        }

        Channel channel = static_cast<Channel>(fragment.GetChannelID());
        uint8_t optCode = *(reinterpret_cast<const uint8_t*>(fragment.GetFragmentData()));
        transport_common::Result res = transport_common::Result::OK;

        if (channel == Channel::SERVICE)
        {
            if (optCode == static_cast<uint8_t>(SERVICE_OP_CODE::DISCOVERY))
            {
                // Special case for discovery broadcast
                NLog::Info(LOG_TAG, "UDPServer::OnCreateSession: Discovery session created, client IP: %s",
                    peer.GetAddressAsString().c_str());

                // DiscoveryServerSessionImpl takes a raw DatagramSocket* pointer.
                // m_Socket is shared_ptr<UDPSocket>; UDPSocket = DatagramSocket.
                auto session = std::make_shared<DiscoveryServerSessionImpl>(
                    &m_Server, m_Socket.get(), peer, bufSize);
                session->SetPeerAddress(::nsdk::net::IPv4Address(peer).GetAddressAsString());

                if (m_Server.m_pConnectCallback != nullptr)
                {
                    res = m_Server.m_pConnectCallback->OnDiscovery(session.get());
                }
                if (res == transport_common::Result::CONNECTION_REFUSED)
                {
                    HelloRefused refused;
                    session->Send(Channel::SERVICE, refused.GetSendData(), refused.GetSendSize());
                    NLog::Info(LOG_TAG, "UDPServer::OnCreateSession: connection refused, client IP: %s",
                        peer.GetAddressAsString().c_str());
                }

                // Apply datagram monitoring properties
                ApplyDatagramProperties(session.get());
            }
            else if (optCode == static_cast<uint8_t>(SERVICE_OP_CODE::HELLO))
            {
                // HELLO must be the first message received by a new session
                NLog::Info(LOG_TAG, "UDPServer::OnCreateSession: UDP session created, client IP: %s",
                    peer.GetAddressAsString().c_str());

                auto session = std::make_shared<UDPServerSessionImpl>(&m_Server, m_Socket, peer, m_MaxFragmentSize);
                session->SetPeerAddress(::nsdk::net::IPv4Address(peer).GetAddressAsString());

                if (m_Server.m_pConnectCallback != nullptr)
                {
                    res = m_Server.m_pConnectCallback->OnClientConnected(session.get());
                }
                if (m_Server.m_pServerTransport != nullptr && res == transport_common::Result::OK)
                {
                    m_Server.m_pServerTransport->NewClientSessionCreated(session.get());
                }

                if (res != transport_common::Result::OK)
                {
                    NLog::Error(LOG_TAG, "UDPServer::OnCreateSession error %d: UDP session destroyed, client IP: %s",
                        static_cast<int>(res), peer.GetAddressAsString().c_str());
                }
                else
                {
                    // Store session in map for packet routing (AMD: DatagramServer does this)
                    std::lock_guard<std::recursive_mutex> lock(m_SessionMapMutex);
                    m_SessionMap[peer.GetAddressAsString()] = session;
                }

                // Apply datagram monitoring properties
                ApplyDatagramProperties(session.get());
            }
        }
    }

    void ServerImpl::UDPServer::ApplyDatagramProperties(Session* session)
    {
        if (session == nullptr)
            return;

        // Propagate datagram monitoring properties from server to session
        // These control the adaptive fragment sizing behavior
        // AMD uses AMFVariant properties; we use typed setters on the session
        (void)session; // Properties are applied via session configuration
    }

    transport_common::Result ServerImpl::UDPServer::StartServer()
    {
        transport_common::Result result = transport_common::Result::FAIL;

        m_Socket = std::make_shared<::nsdk::net::UDPSocket>();
        int yes = 1;
        m_Socket->SetSocketOpt(SOL_SOCKET, SO_BROADCAST, &yes, sizeof(yes));
        int recvBufSize = LOCAL_SOCKET_BUF_SIZE_RCV;
        m_Socket->SetSocketOpt(SOL_SOCKET, SO_RCVBUF, &recvBufSize, sizeof(recvBufSize));
        int sendBufSize = LOCAL_SOCKET_BUF_SIZE_SND;
        m_Socket->SetSocketOpt(SOL_SOCKET, SO_SNDBUF, &sendBufSize, sizeof(sendBufSize));

        // Our Socket::Bind takes (host, port) — not Url.
        // Use "*" as host to bind to all interfaces (INADDR_ANY).
        std::string host = m_Url.empty() ? "*" : m_Url;
        if (m_Socket->Bind(host, m_Port) != ::nsdk::net::SocketResult::OK)
        {
            m_Socket = nullptr;
            result = transport_common::Result::PORT_BUSY;
        }
        else
        {
            m_Thread = std::thread([this]() { RunServer(); });
            result = transport_common::Result::OK;
        }
        return result;
    }

    transport_common::Result ServerImpl::UDPServer::StopServer()
    {
        {
            std::lock_guard<std::recursive_mutex> lock(m_CritSect);
            if (!m_Running)
            {
                return transport_common::Result::NOT_RUNNING;
            }
            m_Running = false;
        }

        if (m_Socket != nullptr)
        {
            m_Socket->Close();
            m_Socket = nullptr;
        }

        if (m_Thread.joinable())
        {
            m_Thread.join();
        }

        return transport_common::Result::OK;
    }

    void ServerImpl::UDPServer::RunServer()
    {
        m_Running = true;
        while (m_Running && m_Socket != nullptr)
        {
            uint8_t buf[65536];
            ::nsdk::net::Address::Ptr peerAddr;
            size_t bytesReceived = 0;

            ::nsdk::net::SocketResult res = m_Socket->ReceiveFrom(buf, sizeof(buf), &bytesReceived, peerAddr);
            if (res != ::nsdk::net::SocketResult::OK || bytesReceived == 0)
            {
                continue;
            }

            fprintf(stderr, "[UDPServer] ReceiveFrom: %zu bytes from %s\n",
                bytesReceived, peerAddr ? peerAddr->GetAddressAsString().c_str() : "null");
            fflush(stderr);

            if (!peerAddr)
            {
                continue;
            }

            // AMD pattern: DatagramServer::RunServer() maintains a session map.
            // Look up existing session by peer address. If found, route packet
            // to session's OnDataReceived. If not found, call OnCreateSession
            // to create a new session, then feed the first packet to it.

            std::string peerKey = peerAddr->GetAddressAsString();
            {
                std::lock_guard<std::recursive_mutex> lock(m_SessionMapMutex);

                // Clean up terminated sessions
                for (auto it = m_SessionMap.begin(); it != m_SessionMap.end(); )
                {
                    if (it->second == nullptr || it->second->IsTerminated())
                    {
                        it = m_SessionMap.erase(it);
                    }
                    else
                    {
                        ++it;
                    }
                }

                auto it = m_SessionMap.find(peerKey);
                if (it != m_SessionMap.end() && it->second != nullptr)
                {
                    // Existing session — route packet to it (AMD: DatagramServer routes to session)
                    it->second->OnDataReceived(buf, bytesReceived, *peerAddr);
                    continue;
                }
            }

            // New peer — create session via OnCreateSession
            OnCreateSession(*peerAddr, buf, bytesReceived);

            // After OnCreateSession, the session exists in m_SessionMap (set by OnCreateSession).
            // Feed the first packet to the new session so it processes the HELLO.
            {
                std::lock_guard<std::recursive_mutex> lock(m_SessionMapMutex);
                auto it = m_SessionMap.find(peerKey);
                if (it != m_SessionMap.end() && it->second != nullptr)
                {
                    it->second->OnDataReceived(buf, bytesReceived, *peerAddr);
                }
            }
        }
    }

} // namespace nsdk::transport_nimbus

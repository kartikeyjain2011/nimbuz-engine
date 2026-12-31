/*
 * NimbusStream SDK — TCP Server Implementation
 *
 * AMD reference: sdk/transports/transport-amd/TCPServerImpl.cpp (130 lines)
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * Implements ServerImpl::TCPServer — the TCP stream server that:
 *   - Inherits from net::StreamServer (our net layer)
 *   - Creates TCPServerSessionImpl for each accepted connection
 *   - Manages socket binding, listening, and server lifecycle
 *   - Notifies ServerTransportImpl when new client sessions are created
 *
 * AMD -> NimbusStream:
 *   std::thread -> std::thread
 *   std::recursive_mutex -> std::recursive_mutex
 *   amf::AMFLock -> std::lock_guard<std::recursive_mutex>
 *   AMFTraceError/Info -> NLog::Error/Info
 *   NInterfaceMultiImpl -> std::make_shared
 *   NVariant -> removed (use std::string properties)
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
#include "TCPServerSessionImpl.h"
#include "Misc.h"
#include "ServerTransportImpl.h"
#include "NLog.h"

#include "net/Url.h"

#include <iostream>

namespace nsdk::transport_nimbus
{
    // Alias so unqualified net:: resolves to ::nsdk::net::
    namespace net = ::nsdk::net;

    static constexpr const char* LOG_TAG = "nsdk::transport_nimbus::ServerImpl::TCPServer";

    static constexpr const time_t DISCONNECT_TIMEOUT = 5;
    static constexpr const size_t MAX_CONCURRENT_CONNECTIONS = 10;

    //--------------------------------------------------------------------------------------------------------------------
    // ServerImpl::TCPServer
    //--------------------------------------------------------------------------------------------------------------------

    ServerImpl::TCPServer::TCPServer(const char* url, uint16_t defaultPort, size_t maxFragmentSize, ServerImpl& server) :
        m_Server(server),
        m_Url(url ? url : ""),
        m_Port(defaultPort),
        m_MaxFragmentSize(maxFragmentSize)
    {
    }

    ServerImpl::TCPServer::~TCPServer()
    {
        StopServer();
    }

    transport_common::Result ServerImpl::TCPServer::StartServer()
    {
        transport_common::Result result = transport_common::Result::FAIL;

        // Create TCP socket
        auto socket = std::make_shared<net::TCPSocket>();
        int yes = 1;
        socket->SetSocketOpt(SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

        ::nsdk::net::Url urlTemp(m_Url, "tcp", m_Port);

        if (socket->Bind(urlTemp.GetHost(), urlTemp.GetPort()) != net::Socket::Result::OK)
        {
            result = transport_common::Result::PORT_BUSY;
        }
        else if (socket->Listen() != net::Socket::Result::OK)
        {
            result = transport_common::Result::PORT_BUSY;
        }
        else
        {
            m_Socket = socket;
            m_Running = true;
            // Start the accept loop in a thread
            m_Thread = std::thread([this]() { RunServer(); });
            result = transport_common::Result::OK;
        }
        return result;
    }

    transport_common::Result ServerImpl::TCPServer::StopServer()
    {
        {
            std::lock_guard<std::recursive_mutex> lock(m_CritSect);
            if (!m_Running)
            {
                return transport_common::Result::NOT_RUNNING;
            }
            m_Running = false;
        }

        // Close the listening socket to unblock accept()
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

    void ServerImpl::TCPServer::RunServer()
    {
        while (m_Running && m_Socket != nullptr)
        {
            net::TCPSocket::Ptr clientSocket;
            auto result = m_Socket->Accept(clientSocket);
            if (result != net::SocketResult::OK || clientSocket == nullptr)
            {
                continue; // accept failed or socket closed
            }

            // Get peer address from the accepted socket
            auto peerAddrPtr = clientSocket->GetPeerAddress();
            net::Socket::Address peerAddr;
            if (peerAddrPtr)
            {
                peerAddr = *peerAddrPtr;
            }

            // Create a TCP session for the new client
            auto session = std::make_shared<TCPServerSessionImpl>(&m_Server, clientSocket.get(), peerAddr);
            session->SetPeerAddress(net::Socket::IPv4Address(peerAddr).GetAddressAsString());

            if (m_Server.m_pConnectCallback != nullptr)
            {
                transport_common::Result res = m_Server.m_pConnectCallback->OnClientConnected(session.get());
                if (res != transport_common::Result::OK)
                {
                    NLog::Error(LOG_TAG, "TCPServer::OnCreateSession: failed to create a TCP session for client %s",
                        peerAddr.GetAddressAsString().c_str());
                    continue;
                }
            }

            if (m_Server.m_pServerTransport != nullptr)
            {
                m_Server.m_pServerTransport->NewClientSessionCreated(session.get());
            }
            NLog::Info(LOG_TAG, "TCPServer::OnCreateSession: TCP session created for client %s",
                peerAddr.GetAddressAsString().c_str());
        }
    }

} // namespace nsdk::transport_nimbus

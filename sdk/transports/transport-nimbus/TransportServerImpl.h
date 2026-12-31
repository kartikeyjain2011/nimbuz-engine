/*
 * NimbusStream SDK — Low-Level Server Implementation
 *
 * File #11 of 38 — Section 2: transport-nimbus
 * AMD reference: sdk/transports/transport-amd/TransportServerImpl.h
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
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

#include "TransportServer.h"
#include "TransportSession.h"
#include "UDPServerSessionImpl.h"

#include "net/Socket.h"
#include "net/UDPSocket.h"
#include "net/TCPSocket.h"

#include <mutex>
#include <thread>
#include <memory>
#include <string>
#include <map>

namespace nsdk::transport_nimbus
{
    class ServerTransportImpl;
    class OnClientConnectCallback;
    class OnFillOptionsCallback;

    class ServerImpl
    {
    public:
        typedef std::shared_ptr<ServerImpl> Ptr;

    private:
        // -----------------------------------------------------------------
        // UDPServer — UDP datagram server (matches AMD's ServerImpl::UDPServer)
        // AMD: inherits net::DatagramServer + std::thread
        // NimbusStream: standalone with std::thread
        // -----------------------------------------------------------------
        class UDPServer
        {
        public:
            typedef std::shared_ptr<UDPServer> Ptr;

            UDPServer(const char* url, uint16_t defaultPort, size_t maxFragmentSize, ServerImpl& server);
            ~UDPServer();

            transport_common::Result StartServer();
            transport_common::Result StopServer();

            void OnCreateSession(const ::nsdk::net::Address& peer, uint8_t* buf, size_t bufSize);
            void RunServer();

        private:
            void ApplyDatagramProperties(Session* session);

            mutable std::recursive_mutex                      m_CritSect;
            ServerImpl&                             m_Server;
            std::string                             m_Url;
            uint16_t                                m_Port;
            uint32_t                                m_MaxFragmentSize;
            std::thread                             m_Thread;
            std::shared_ptr<::nsdk::net::UDPSocket>    m_Socket;
            bool                                    m_Running = false;

            // Session map — AMD's DatagramServer base class provides this.
            // Maps peer address string → session for packet routing.
            std::recursive_mutex                                                          m_SessionMapMutex;
            std::map<std::string, std::shared_ptr<UDPServerSessionImpl>>        m_SessionMap;
        };

        // -----------------------------------------------------------------
        // TCPServer — TCP stream server (matches AMD's ServerImpl::TCPServer)
        // AMD: inherits net::StreamServer + std::thread
        // NimbusStream: standalone with std::thread
        // -----------------------------------------------------------------
        class TCPServer
        {
        public:
            typedef std::shared_ptr<TCPServer> Ptr;

            TCPServer(const char* url, uint16_t defaultPort, size_t maxFragmentSize, ServerImpl& server);
            ~TCPServer();

            transport_common::Result StartServer();
            transport_common::Result StopServer();

            void RunServer();

        private:
            mutable std::recursive_mutex                      m_CritSect;
            ServerImpl&                             m_Server;
            std::string                             m_Url;
            uint16_t                                m_Port;
            size_t                                  m_MaxFragmentSize;
            std::thread                             m_Thread;
            std::shared_ptr<::nsdk::net::TCPSocket>      m_Socket;
            bool                                    m_Running = false;
        };

    public:
        ServerImpl();

        // Server interface
        transport_common::Result SetName(const char* name);
        transport_common::Result SetDatagramSize(size_t size);
        transport_common::Result Activate(const char* url, OnClientConnectCallback* connectCallback);
        transport_common::Result Deactivate();
        transport_common::Result SetOptionProvider(OnFillOptionsCallback* provider);
        void SetSessionTimeoutEnabled(bool timeoutEnabled);

        // Helpers
        const std::string& GetName() const noexcept;
        uint16_t GetPort() const noexcept;
        size_t GetDatagramSize() const noexcept;

        void FillOptions(bool discovery, Session* session, void* options);

        inline bool IsUDPSupported() const { return m_UDPServer != nullptr; }
        inline bool IsTCPSupported() const { return m_TCPServer != nullptr; }

        bool IsConnected() const noexcept;
        void SetConnected(bool val) noexcept;

        bool AuthorizeDiscoveryRequest(Session* session, const std::string& deviceID);
        bool AuthorizeConnectionRequest(Session* session, const std::string& deviceID);

        void SetServerTransport(ServerTransportImpl* pServerTransport) { m_pServerTransport = pServerTransport; }
        ServerTransportImpl* GetServerTransport() { return m_pServerTransport; }

        // Property support (replaces AMD's AMFPropertyStorageEx)
        void SetProperty(const char* name, int64_t value);
        bool GetProperty(const char* name, int64_t* value) const;

    private:
        ServerImpl(const ServerImpl&) = delete;
        ServerImpl& operator=(const ServerImpl&) = delete;

    private:
        mutable std::recursive_mutex          m_CritSect;
        bool                        m_Connected = false;
        std::string                 m_Name;
        uint16_t                    m_Port = 0;
        size_t                      m_MaxFragmentSize = 0;
        OnClientConnectCallback*    m_pConnectCallback = nullptr;
        OnFillOptionsCallback*      m_pOptionsProvider = nullptr;
        UDPServer::Ptr              m_UDPServer;
        TCPServer::Ptr              m_TCPServer;
        ServerTransportImpl*        m_pServerTransport = nullptr;
        bool                        m_PairingModeEnabled = false;
        std::map<std::string, int64_t> m_Properties;
    };

} // namespace nsdk::transport_nimbus

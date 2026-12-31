/*
 * NimbusStream SDK — Client Network Implementation (Header)
 * AMD ref: transport-amd/ClientImpl.h (131 lines)
 * Namespace: nsdk::transport_nimbus
 *
 * Client-side network manager: server discovery (UDP broadcast),
 * connection establishment (UDP datagram or TCP stream),
 * session creation, codec negotiation, activation/deactivation.
 *
 * AMD → NimbusStream:
 *   NInterfaceImpl → std::enable_shared_from_this
 *   std::thread → std::thread
 *   std::recursive_mutex → std::recursive_mutex
 *   net::DatagramClient/StreamClient → same (our net layer)
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
#endif

#include "TransportClient.h"
#include "ServerDiscovery.h"
#include "ClientSessionImpl.h"
#include "DgramClientSessionFlowCtrl.h"
#include "Codec.h"

#include "net/Url.h"
#include "net/DatagramClient.h"
#include "net/StreamClient.h"
#include "net/ClientSession.h"

#include <list>
#include <string>
#include <vector>
#include <mutex>
#include <thread>
#include <atomic>
#include <memory>
#include <ctime>

namespace nsdk::transport_nimbus
{
    class DatagramClientSessionImpl;

    class ClientImpl : public Client,
                       public ReceiverCallback,
                       public std::enable_shared_from_this<ClientImpl>
    {
        friend class ClientSessionImpl;

        // ── Inner classes that override OnCreateSession ──────────────────
        // AMD pattern: ClientImpl::DatagramClient and ClientImpl::StreamClient
        // override the pure virtual OnCreateSession to create our session types.

        class DatagramClientInner : public ::nsdk::net::DatagramClient
        {
        public:
            DatagramClientInner(ClientImpl* clientImpl) : m_ClientImpl(clientImpl) {}
            virtual ~DatagramClientInner() = default;

            virtual ::nsdk::net::ClientSession::Ptr OnCreateSession(
                const ::nsdk::net::Address& peer,
                ::nsdk::net::Socket* connectSocket, void* params) override;

        private:
            ClientImpl* m_ClientImpl;
        };

        class StreamClientInner
        {
        public:
            StreamClientInner(ClientImpl* clientImpl) : m_ClientImpl(clientImpl) {}
            virtual ~StreamClientInner() = default;

            ::nsdk::net::ClientSession::Ptr Connect(const ::nsdk::net::Url& url, void* params);

        private:
            ClientImpl* m_ClientImpl;
        };

    public:
        typedef std::shared_ptr<ClientImpl> Ptr;

        ClientImpl();
        virtual ~ClientImpl();

        // ── Discovery ────────────────────────────────────────────────────
        transport_common::Result EnumerateServers(
            const char* clientID, unsigned short port, time_t timeoutSec,
            size_t* const numOfServers, ServerEnumCallback* callback);

        transport_common::Result GetServerParameters(
            size_t serverIdx, ServerParameters** params);

        transport_common::Result QueryServerInfo(
            const char* clientID, const char* url, unsigned short port,
            time_t timeoutSec, ServerEnumCallback* callback);

        // ── Connection ───────────────────────────────────────────────────
        transport_common::Result ConnectToServerAndQueryParameters(
            const char* url, const char* clientID,
            Session** session, ServerParameters** params);

        transport_common::Result SetTimeout(time_t timeoutSec);

        transport_common::Result AddVideoCodec(const VideoCodec& codec);
        transport_common::Result AddAudioCodec(const AudioCodec& codec);

        // ── Activation ───────────────────────────────────────────────────
        transport_common::Result Activate();
        transport_common::Result Deactivate();

        // ── Helpers ──────────────────────────────────────────────────────
        void SetSession(ClientSessionImpl* session);
        void SetDatagramSize(size_t datagramSize);

        // Returns the shared_ptr that owns the current session.
        // ClientTransportImpl uses this after Connect() to get a proper
        // shared_ptr instead of reinterpret_casting a raw pointer.
        std::shared_ptr<ClientSessionImpl> GetSessionOwner() const
        {
            std::lock_guard<std::recursive_mutex> lock(m_CritSect);
            return m_SessionOwner;
        }

        // ── ReceiverCallback ─────────────────────────────────────────────
        void OnMessageReceived(Session* session, Channel channel, int msgID,
                               const void* message, size_t messageSize) override;
        void OnTerminate(Session* session, TerminationReason reason) override;

        // ── Property support ─────────────────────────────────────────────
        void SetProperty(const char* name, const std::string& value);
        bool GetProperty(const char* name, std::string& value) const;

    protected:
        void RunLoop(); // thread entry point (replaces AMD's AMFThread::Run)

    private:
        ClientImpl(const ClientImpl&) = delete;
        ClientImpl& operator=(const ClientImpl&) = delete;

        transport_common::Result EstablishUDPConnection(
            const ::nsdk::net::Url& url, ClientSessionImpl** session,
            size_t datagramSize = 0);
        transport_common::Result EstablishTCPConnection(
            const ::nsdk::net::Url& url, ClientSessionImpl** session);

    private:
        // AMD uses amf::AMFCriticalSection which is recursive.
        // std::recursive_mutex matches that behavior exactly.
        mutable std::recursive_mutex            m_CritSect;
        ServerParametersImpl::Collection    m_Servers;
        bool                                m_ServersEnumerated = false;
        ClientSessionImpl*                  m_Session = nullptr;
        std::atomic<bool>                   m_WaitingForIncoming{ false };
        std::atomic<bool>                   m_WaitForHelloResponse{ false };
        unsigned short                      m_DiscoveryPort = 0;
        time_t                              m_Timeout = 0;
        size_t                              m_DatagramSize = 0;
        // Holds either a DatagramClient::Ptr or StreamClient::Ptr.
        // AMD had a common net::Client base; we use shared_ptr<void> as a
        // type-erased owner until a common base is introduced.
        std::shared_ptr<void>               m_Client;
        std::shared_ptr<ClientSessionImpl>  m_SessionOwner; // Keeps session alive (replaces AMD's Acquire/Release)
        size_t                              m_RxMaxFragmentSize = 0;
        size_t                              m_TxMaxFragmentSize = 0;

        std::atomic<bool>                   m_Terminated{ false };
        ServerParameters::Ptr               m_CurrentServer;
        ::nsdk::net::Url                    m_CurrentServerUrl;
        std::string                         m_Transport;
        transport_common::Result            m_ConnectionStatus;

        std::vector<VideoCodec>             m_VideoCodecs;
        std::vector<AudioCodec>             m_AudioCodecs;

        std::thread                         m_RunThread;
        std::map<std::string, std::string>  m_Properties;
    };

} // namespace nsdk::transport_nimbus

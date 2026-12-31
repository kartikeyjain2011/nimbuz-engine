/*
 * NimbusStream SDK — Server Session Implementation
 *
 * File #9 of 38 — Section 2: transport-nimbus
 * AMD reference: sdk/transports/transport-amd/ServerSessionImpl.h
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

#include "TransportSession.h"
#include "FlowCtrlProtocol.h"

#include <string>
#include <mutex>
#include <memory>
#include <atomic>

namespace nsdk::transport_nimbus
{
    class ServerImpl;

    class ServerSessionImpl : public Session
    {
    public:
        ServerSessionImpl(ServerImpl* server);
        virtual ~ServerSessionImpl();

        // Session interface
        virtual void                        RegisterReceiverCallback(ReceiverCallback* callback) override;
        virtual void                        UpgradeProtocol(uint32_t version) override;
        virtual void                        Terminate() override;
        virtual bool                        IsTerminated() const noexcept override;
        virtual transport_common::Result    Send(Channel channel, const void* msg, size_t msgLen) override;
        virtual const char*                 GetPeerUrl() const noexcept override;
        virtual const char*                 GetPeerPlatform() const noexcept override;
        virtual transport_common::SessionHandle GetSessionHandle() const noexcept override { return m_SessionHandle; }

        // Peer info setters
        void SetPeerAddress(const std::string& address);
        void SetPeerPlatform(const std::string& platform);

        // Hello handshake population
        void PopulateOptionsFromHello(const std::string& clientID,
                                      const std::string& platform,
                                      uint32_t protocolVersion);

        // Activity tracking for timeout monitoring
        void UpdateActivity();
        npts GetLastActivityTime() const noexcept;

        // Client identity
        const char* GetClientID() const noexcept;
        uint32_t GetProtocolVersion() const noexcept;

    protected:
        void TimeoutNotify();
        void TerminateNotify();
        void DisconnectNotify(ReceiverCallback::TerminationReason reason);

    protected:
        ServerImpl*         m_Server = nullptr;
        ReceiverCallback*   m_Callback = nullptr;
        mutable std::recursive_mutex  m_Guard;
        std::string         m_PeerAddress;
        std::string         m_PeerPlatform;
        std::string         m_ClientID;
        std::atomic<bool>   m_Terminated{ false };
        uint32_t            m_ProtocolVersion = 0;
        npts                m_LastActivityTime = 0;
        static transport_common::SessionHandle m_UniqID;
        transport_common::SessionHandle m_SessionHandle{ 0 };
    };

} // namespace nsdk::transport_nimbus

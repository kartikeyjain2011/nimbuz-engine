/*
 * NimbusStream SDK — Client Session Implementation
 *
 * File #10 of 38 — Section 2: transport-nimbus
 * AMD reference: sdk/transports/transport-amd/ClientSessionImpl.h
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
#include "DgramClientSessionFlowCtrl.h"

#include "net/Socket.h"
#include "net/ClientSession.h"

#include <mutex>
#include <memory>

namespace nsdk::transport_nimbus
{
    class ClientImpl;
    class ServerParameters;

    class ClientSessionImpl : public Session
    {
    public:
        typedef std::shared_ptr<ClientSessionImpl> Ptr;

    protected:
        ClientSessionImpl(ClientImpl* client);
        void NotifyTerminationCallbacks(ReceiverCallback::TerminationReason reason);

    public:
        virtual ~ClientSessionImpl();
        virtual void RegisterReceiverCallback(ReceiverCallback* callback) override;
        virtual ::nsdk::net::ClientSession::Result WaitForIncomingMessages() = 0;

        inline std::shared_ptr<ServerParameters> GetServerParameters() const { return m_ServerParams; }
        inline void SetServerParameters(std::shared_ptr<ServerParameters> params) { m_ServerParams = params; }

        virtual const char* GetPeerPlatform() const noexcept override;
        virtual const char* GetPeerUrl() const noexcept override;
        virtual transport_common::SessionHandle GetSessionHandle() const noexcept override { return m_SessionHandle; }

    protected:
        mutable std::recursive_mutex                      m_CritSect;
        ReceiverCallback*                       m_Callback = nullptr;
        ClientImpl*                             m_Client = nullptr;
        std::shared_ptr<ServerParameters>       m_ServerParams;
        transport_common::SessionHandle         m_SessionHandle;
    };

    // =========================================================================
    // DatagramClientSessionImpl — UDP datagram client session
    //
    // AMD: nsdk::transport_amd::DatagramClientSessionImpl
    //   inherits AMFInterfaceBase + ClientSessionImpl + DatagramClientSessionFlowCtrl
    //   Handles UDP datagram fragmentation/reassembly for client-side sessions.
    // =========================================================================

    class DatagramClientSessionImpl : public ClientSessionImpl, public DatagramClientSessionFlowCtrl
    {
    public:
        typedef std::shared_ptr<DatagramClientSessionImpl> Ptr;

        DatagramClientSessionImpl(ClientImpl* client, ::nsdk::net::Socket* sock, const NSocketAddress& peer, size_t receiveBufSize);
        virtual ~DatagramClientSessionImpl();

        virtual DatagramClientSessionFlowCtrl::Result OnInit() override;
        virtual DatagramClientSessionFlowCtrl::Result OnSessionTimeout() override;
        virtual ::nsdk::net::ClientSession::Result OnSessionClose() override;
        virtual void    Terminate() override;
        virtual bool    IsTerminated() const noexcept override;

        virtual ::nsdk::net::ClientSession::Result    WaitForIncomingMessages() override;
        virtual transport_common::Result Send(Channel channel, const void* msg, size_t msgLen) override;
        virtual void    UpgradeProtocol(uint32_t version) override;

    protected:
        virtual void OnCompleteMessage(FlowCtrlProtocol::MessageID msgID, const void* buf, size_t size,
                                       const NSocketAddress& receivedFrom, uint8_t optional) override;
    };

    // =========================================================================
    // StreamClientSessionImpl — TCP stream client session
    //
    // AMD: nsdk::transport_amd::StreamClientSessionImpl
    //   inherits AMFInterfaceBase + ClientSessionImpl + net::StreamClientSession
    //   Handles TCP stream-based messaging for client-side sessions.
    // =========================================================================

    class StreamClientSessionImpl : public ClientSessionImpl
    {
    public:
        typedef std::shared_ptr<StreamClientSessionImpl> Ptr;

        StreamClientSessionImpl(ClientImpl* client, ::nsdk::net::Socket* sock, const NSocketAddress& peer, size_t receiveBufSize);
        virtual ~StreamClientSessionImpl();

        virtual ::nsdk::net::ClientSession::Result OnInit();
        virtual ::nsdk::net::ClientSession::Result OnSessionTimeout();
        virtual ::nsdk::net::ClientSession::Result OnSessionClose();
        virtual void    Terminate() override;
        virtual bool    IsTerminated() const noexcept override;

        virtual ::nsdk::net::ClientSession::Result    WaitForIncomingMessages() override;

        virtual bool    OnTickNotify();
        virtual bool    OnDataReceived();
        virtual void    UpgradeProtocol(uint32_t /*version*/) override {}

        virtual transport_common::Result Send(Channel channel, const void* msg, size_t msgLen) override;

    private:
        StreamFlowCtrlProtocol m_FlowCtrl;
    };

} // namespace nsdk::transport_nimbus

/*
 * NimbusStream SDK — TCP Server Session Implementation
 *
 * File #13 (TCPServerSessionImpl.h) — Section 2: transport-nimbus
 * AMD reference: sdk/transports/transport-amd/TCPServerSessionImpl.h
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * AMD's TCPServerSessionImpl.h defines:
 *   - TCPServerSessionImpl: server-side TCP session
 *   - Inherits ServerSessionImpl
 *   - Manages StreamFlowCtrlProtocol for TCP framing
 *   - Thread for receiving messages from client
 *
 * NimbusStream changes:
 *   - nsdk::net::StreamSocket → NStreamSocket (forward-declared)
 *   - std::thread → std::thread
 *   - std::recursive_mutex → std::recursive_mutex
 *   - Same session lifecycle, same message routing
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

#include "ServerSessionImpl.h"
#include "FlowCtrlProtocol.h"

#include "net/ClientSession.h"
#include "net/StreamServerSession.h"

#include <thread>
#include <atomic>
#include <memory>

namespace nsdk::transport_nimbus
{
    class TCPServerSessionImpl : public ServerSessionImpl
    {
    public:
        typedef std::shared_ptr<TCPServerSessionImpl> Ptr;

        TCPServerSessionImpl(ServerImpl* server, ::nsdk::net::TCPSocket* socket, const NSocketAddress& peer);
        virtual ~TCPServerSessionImpl();

        // Session interface
        virtual transport_common::Result Send(Channel channel, const void* msg, size_t msgLen) override;
        virtual void    Terminate() override;
        virtual bool    IsTerminated() const noexcept override;
        virtual void    UpgradeProtocol(uint32_t /*version*/) override {}

        // Net session lifecycle (matches AMD's net::StreamServerSession)
        virtual ::nsdk::net::ClientSession::Result OnInit();
        virtual ::nsdk::net::ClientSession::Result OnDataAvailable();
        virtual ::nsdk::net::ClientSession::Result OnSessionTimeout();
        virtual ::nsdk::net::ClientSession::Result OnSessionClose();

        void StartReceiving();

    private:
        void ReceiverLoop();

        mutable std::recursive_mutex              m_SendCS;
        NSocketAddress                  m_Peer;
        ::nsdk::net::TCPSocket*         m_Socket;
        StreamFlowCtrlProtocol          m_FlowCtrl;
        std::thread                     m_ReceiverThread;
        // NOTE: m_Terminated is inherited from ServerSessionImpl — do NOT redeclare here.
        // The old duplicate caused the parent's m_Terminated and child's m_Terminated to be
        // different variables, so setting one didn't affect the other (session leak / double-terminate).
    };

} // namespace nsdk::transport_nimbus

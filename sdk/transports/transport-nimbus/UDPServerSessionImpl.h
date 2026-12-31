/*
 * NimbusStream SDK — UDP Server Session Implementation
 *
 * File #16 (UDPServerSessionImpl.h) — Section 2: transport-nimbus
 * AMD reference: sdk/transports/transport-amd/UDPServerSessionImpl.h
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * AMD's UDPServerSessionImpl.h defines:
 *   - UDPServerSessionImpl: server-side UDP session
 *   - Inherits ServerSessionImpl
 *   - Implements FlowCtrlProtocol callbacks for fragment processing
 *   - Manages per-client UDP address and datagram flow control
 *
 * NimbusStream changes:
 *   - nsdk::net::DatagramSocket → NDatagramSocket (forward-declared)
 *   - nsdk::net::Socket::Address → NSocketAddress
 *   - std::recursive_mutex → std::recursive_mutex
 *   - Same session lifecycle, same fragment processing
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
#include "net/DatagramServerSession.h"

#include <mutex>
#include <memory>
#include <atomic>

namespace nsdk::transport_nimbus
{
    class UDPServerSessionImpl :
        public ServerSessionImpl,
        public FlowCtrlProtocol::ProcessIncomingCallback,
        public FlowCtrlProtocol::ProcessOutgoingCallback
    {
    public:
        typedef std::shared_ptr<UDPServerSessionImpl> Ptr;

        UDPServerSessionImpl(ServerImpl* server, std::shared_ptr<::nsdk::net::UDPSocket> socket,
                             const NSocketAddress& clientAddr, uint32_t maxFragmentSize);
        virtual ~UDPServerSessionImpl();

        // Session interface
        virtual transport_common::Result Send(Channel channel, const void* msg, size_t msgLen) override;
        virtual void    Terminate() override;
        virtual void    UpgradeProtocol(uint32_t version) override;
        virtual bool    IsTerminated() const noexcept override;

        // Net session lifecycle
        virtual ::nsdk::net::ClientSession::Result OnInit();
        virtual bool    OnTickNotify();
        virtual ::nsdk::net::ClientSession::Result OnDataReceived(const void* request, size_t requestSize, const NSocketAddress& receivedFrom);
        virtual ::nsdk::net::ClientSession::Result OnSessionTimeout();
        virtual ::nsdk::net::ClientSession::Result OnSessionClose();
        NSocketResult SendRaw(const void* buf, size_t size, size_t* const bytesSent, int flags);

        void ProcessDatagram(const void* data, size_t size, const NSocketAddress& from);
        void Tick();

        inline const NSocketAddress& GetClientAddress() const { return m_ClientAddr; }

        // Property change notification (replaces AMD's OnPropertyChanged)
        void OnPropertyChanged(const char* name);

    protected:
        // FlowCtrlProtocol::ProcessIncomingCallback
        virtual void OnCompleteMessage(FlowCtrlProtocol::MessageID msgID, const void* buf, size_t size,
                                       const NSocketAddress& receivedFrom, uint8_t optional) override;
        virtual NSocketResult OnRequestFragment(const FlowCtrlProtocol::Fragment& fragment) override;

        // FlowCtrlProtocol::ProcessOutgoingCallback
        virtual NSocketResult OnFragmentReady(const FlowCtrlProtocol::Fragment& fragment, bool last) override;
        virtual void OnSetMaxFragmentSize(size_t fragmentSize) override;

    private:
        UDPServerSessionImpl(const UDPServerSessionImpl&) = delete;
        UDPServerSessionImpl& operator=(const UDPServerSessionImpl&) = delete;

        uint32_t m_SeqNum = 0;

    protected:
        std::shared_ptr<::nsdk::net::UDPSocket>    m_Socket;
        FlowCtrlProtocol::Ptr               m_pFlowCtrl;
        NSocketAddress                      m_ClientAddr;
        size_t                              m_TxMaxFragmentSize = 0;    // Max payload supported by server
        size_t                              m_RxMaxFragmentSize = 0;    // Max payload size received by server
        // NOTE: m_Terminated is inherited from ServerSessionImpl — do NOT redeclare here.
        // The old duplicate caused the parent's m_Terminated and child's m_Terminated to be
        // different variables, so setting one didn't affect the other (session leak / double-terminate).
        mutable std::recursive_mutex                  m_SendGuard;
    };

} // namespace nsdk::transport_nimbus

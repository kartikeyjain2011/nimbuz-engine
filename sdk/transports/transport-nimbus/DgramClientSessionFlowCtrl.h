/*
 * NimbusStream SDK — Datagram Client Session Flow Control
 *
 * AMD reference: sdk/transports/transport-amd/DgramClientSessionFlowCtrl.h (108 lines)
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * AMD's DgramClientSessionFlowCtrl.h defines:
 *   - DatagramClientSessionFlowCtrl: combines DatagramClientSession with
 *     FlowCtrlProtocol for client-side UDP datagram flow control
 *   - Inner classes: OutgoingCB, SendCB, BroadcastCB for fragment dispatch
 *   - Methods: SendDatagram, BroadcastDatagram, Send, Broadcast
 *   - Manages per-peer FlowCtrlProtocol instances for multi-peer receive
 *
 * NimbusStream changes:
 *   - net::DatagramClientSession -> standalone class
 *   - net::Socket::Address -> NSocketAddress
 *   - net::Socket::Result -> NSocketResult
 *   - std::shared_ptr -> std::shared_ptr
 *   - -> removed
 *   - Same flow control logic, same callback structure
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
#endif

#include "FlowCtrlProtocol.h"
#include "Channels.h"

#include "net/Socket.h"
#include "net/ClientSession.h"

#include <map>
#include <memory>
#include <mutex>
#include <atomic>

namespace nsdk::transport_nimbus
{

    // =========================================================================
    // DatagramClientSessionFlowCtrl — client-side UDP flow control
    //
    // AMD: nsdk::transport_amd::DatagramClientSessionFlowCtrl
    //   inherits net::DatagramClientSession + FlowCtrlProtocol::ProcessIncomingCallback
    //   Contains inner OutgoingCB, SendCB, BroadcastCB classes for fragment dispatch.
    //   Manages send/broadcast flow control with per-peer protocol instances.
    // =========================================================================

    class DatagramClientSessionFlowCtrl :
        protected FlowCtrlProtocol::ProcessIncomingCallback
    {
    public:
        typedef std::shared_ptr<DatagramClientSessionFlowCtrl> Ptr;

        enum class Result
        {
            OK,
            FAIL,
            TIMEOUT,
            REFUSED,
            INVALID_VERSION
        };

        virtual void EnableProfile(bool bEnable);
        void UpgradeProtocol(uint32_t version);

        void SetTimeout(time_t timeout) { m_Timeout = timeout; }

    private:
        // -----------------------------------------------------------------
        // OutgoingCB — base class for outgoing fragment callbacks
        // -----------------------------------------------------------------
        class OutgoingCB : public FlowCtrlProtocol::ProcessOutgoingCallback
        {
        public:
            OutgoingCB();

            inline void SetSession(DatagramClientSessionFlowCtrl* session) { m_Session = session; }

            inline int GetSocketFlags() const noexcept { return m_SocketFlags; }
            inline void SetSocketFlags(int flags) noexcept { m_SocketFlags = flags; }

        protected:
            DatagramClientSessionFlowCtrl* m_Session = nullptr;
            int m_SocketFlags = 0;
        };

        // -----------------------------------------------------------------
        // SendCB — sends fragments to the connected peer
        // -----------------------------------------------------------------
        class SendCB : public OutgoingCB
        {
        public:
            SendCB() {}

        protected:
            virtual NSocketResult OnFragmentReady(const FlowCtrlProtocol::Fragment& fragment, bool last) override;
            virtual void OnSetMaxFragmentSize(size_t fragmentSize) override;
        };
        friend class SendCB;

        // -----------------------------------------------------------------
        // BroadcastCB — broadcasts fragments to all peers
        // -----------------------------------------------------------------
        class BroadcastCB : public OutgoingCB
        {
        public:
            BroadcastCB() {}

        protected:
            virtual NSocketResult OnFragmentReady(const FlowCtrlProtocol::Fragment& fragment, bool last) override;
            virtual void OnSetMaxFragmentSize(size_t fragmentSize) override;
        };
        friend class BroadcastCB;

    protected:
        DatagramClientSessionFlowCtrl(::nsdk::net::Socket* sock, const NSocketAddress& peer, size_t receiveBufSize, time_t timeout);
        virtual NSocketResult OnRequestFragment(const FlowCtrlProtocol::Fragment& fragment) override;

    public:
        virtual ~DatagramClientSessionFlowCtrl() = default;

        // Send to connected peer
        NSocketResult SendDatagram(const void* buf, size_t bufSize, size_t* const bytesSent = nullptr, int flags = 0);
        NSocketResult SendDatagramTo(const NSocketAddress& peer, const void* buf, size_t bufSize, size_t* const bytesSent = nullptr, int flags = 0);

        // Broadcast to all
        NSocketResult BroadcastDatagram(const void* buf, size_t bufSize, size_t* const bytesSent = nullptr, int flags = 0);

        // Flow-controlled send/broadcast (fragments message through FlowCtrlProtocol)
        NSocketResult Send(const void* buf, size_t bufSize, uint8_t optional, size_t* const bytesSent = nullptr, int flags = 0);
        NSocketResult Broadcast(const void* buf, size_t bufSize, uint8_t optional, size_t* const bytesSent = nullptr, int flags = 0);

    private:
        NSocketResult SendOrBroadcastMessage(const void* buf, size_t bufSize, uint8_t optional,
                                              size_t* const bytesSent, int flags,
                                              std::unique_ptr<FlowCtrlProtocol>& pFlowCtrl,
                                              OutgoingCB& callback);

    protected:
        virtual bool OnTickNotify();
        virtual Result OnDataReceived(const void* request, size_t requestSize, const NSocketAddress& receivedFrom);
        virtual Result OnInit() { return Result::OK; }
        virtual Result OnSessionTimeout() { return Result::TIMEOUT; }
        virtual ::nsdk::net::ClientSession::Result OnSessionClose() { return ::nsdk::net::ClientSession::Result::OK; }

    protected:
        ::nsdk::net::Socket*                    m_Socket = nullptr;
        NSocketAddress                      m_PeerAddress;
        time_t                              m_Timeout = 0;
        size_t                              m_TxMaxFragmentSize = FlowCtrlProtocol::MAX_DATAGRAM_SIZE;
        std::unique_ptr<FlowCtrlProtocol>   m_pFlowCtrl;
        SendCB                              m_SendCB;
        std::unique_ptr<FlowCtrlProtocol>   m_pFlowCtrlBroadcast;
        BroadcastCB                         m_BroadcastCB;
        typedef std::map<NSocketAddress, std::unique_ptr<FlowCtrlProtocol>> FlowCtrlProtocolMap;
        FlowCtrlProtocolMap                 m_ReceiverFlowCtrl;

    public:
        inline void SetTxMaxFragmentSize(size_t size) { m_TxMaxFragmentSize = size; }
        inline size_t GetTxMaxFragmentSize() const { return m_TxMaxFragmentSize; }
    };

} // namespace nsdk::transport_nimbus

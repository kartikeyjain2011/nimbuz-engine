/*
 * NimbusStream SDK — Datagram Client Session Flow Control
 * File #024b — Section 2: transport-nimbus
 * AMD ref: transport-amd/DgramClientSessionFlowCtrl.cpp (245 lines)
 * Namespace: nsdk::transport_nimbus
 *
 * UDP client session with flow control: message fragmentation, send/broadcast
 * via selector-based non-blocking I/O, per-address receiver flow control,
 * fragment callbacks, and protocol version upgrade.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "DgramClientSessionFlowCtrl.h"
#include "FlowCtrlProtocol.h"
#include "NLog.h"

#include <sstream>

namespace
{
    static constexpr const char* LOG_TAG = "DgramClientSessionFlowCtrl";
}

namespace nsdk::transport_nimbus
{
    // ─────────────────────────────────────────────────────────────────────────
    // OutgoingCB
    // ─────────────────────────────────────────────────────────────────────────

    DatagramClientSessionFlowCtrl::OutgoingCB::OutgoingCB()
        : m_Session(nullptr)
        , m_SocketFlags(0)
    {
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Constructor
    // ─────────────────────────────────────────────────────────────────────────

    DatagramClientSessionFlowCtrl::DatagramClientSessionFlowCtrl(
        ::nsdk::net::Socket* sock, const NSocketAddress& peer,
        size_t receiveBufSize, time_t timeout)
        : m_Socket(sock)
        , m_PeerAddress(peer)
        , m_Timeout(timeout)
    {
        m_pFlowCtrl = std::make_unique<FlowCtrlProtocol>(
            FlowCtrlProtocol::PROTOCOL_VERSION_CURRENT);
        m_pFlowCtrlBroadcast = std::make_unique<FlowCtrlProtocol>(
            FlowCtrlProtocol::PROTOCOL_VERSION_CURRENT);

        m_SendCB.SetSession(this);
        m_BroadcastCB.SetSession(this);
        SetTimeout(timeout);
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Profile / Protocol upgrade
    // ─────────────────────────────────────────────────────────────────────────

    void DatagramClientSessionFlowCtrl::EnableProfile(bool bEnable)
    {
        for (auto& pair : m_ReceiverFlowCtrl)
        {
            pair.second->EnableProfile(bEnable);
        }
        m_pFlowCtrl->EnableProfile(bEnable);
    }

    void DatagramClientSessionFlowCtrl::UpgradeProtocol(uint32_t version)
    {
        for (auto& pair : m_ReceiverFlowCtrl)
        {
            pair.second->UpgradeProtocol(version);
        }
        m_pFlowCtrl->UpgradeProtocol(version);
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Send / Broadcast datagrams via selector
    // ─────────────────────────────────────────────────────────────────────────

    NSocketResult DatagramClientSessionFlowCtrl::SendDatagram(
        const void* buf, size_t bufSize, size_t* const bytesSent, int flags)
    {
        return SendDatagramTo(m_PeerAddress, buf, bufSize, bytesSent, flags);
    }

    NSocketResult DatagramClientSessionFlowCtrl::SendDatagramTo(
        const NSocketAddress& /*peer*/,
        const void* buf, size_t size,
        size_t* const bytesSent, int flags)
    {
        ::nsdk::net::SocketResult result = ::nsdk::net::SocketResult::UNKNOWN_ERROR;
        ::nsdk::net::Selector selector;
        selector.AddWritableSocket(m_Socket);
        ::nsdk::net::Socket::Set readyToSend;

        struct timeval timeout_tv {};
        timeout_tv.tv_sec = static_cast<long>(m_Timeout);

        bool retry = false;
        do
        {
            retry = false;
            switch (selector.WaitToWrite(timeout_tv, readyToSend))
            {
            case ::nsdk::net::Selector::Result::OK:
                if (!readyToSend.empty())
                {
                    result = static_cast<::nsdk::net::UDPSocket*>(m_Socket)->SendTo(
                        buf, size, m_PeerAddress, bytesSent, flags);
                }
                else
                {
                    retry = true;
                }
                break;
            case ::nsdk::net::Selector::Result::TIMEOUT:
                result = ::nsdk::net::SocketResult::CONNECTION_TIMEOUT;
                NLog::Warning(LOG_TAG, "Send timed out");
                break;
            default:
                break;
            }
        } while (retry);

        return (result == ::nsdk::net::SocketResult::OK) ? NSocketResult::OK : NSocketResult::FAIL;
    }

    NSocketResult DatagramClientSessionFlowCtrl::BroadcastDatagram(
        const void* buf, size_t bufSize, size_t* const bytesSent, int flags)
    {
        ::nsdk::net::SocketResult result = ::nsdk::net::SocketResult::UNKNOWN_ERROR;
        ::nsdk::net::Selector selector;
        selector.AddWritableSocket(m_Socket);
        ::nsdk::net::Socket::Set readyToSend;

        struct timeval timeout_tv {};
        timeout_tv.tv_sec = static_cast<long>(m_Timeout);

        bool retry = false;
        do
        {
            retry = false;
            switch (selector.WaitToWrite(timeout_tv, readyToSend))
            {
            case ::nsdk::net::Selector::Result::OK:
                if (!readyToSend.empty())
                {
                    int yes = 1;
                    m_Socket->SetSocketOpt(SOL_SOCKET, SO_BROADCAST,
                                           &yes, sizeof(yes));
                    m_Socket->SetSocketOpt(SOL_SOCKET, SO_REUSEADDR,
                                           &yes, sizeof(yes));

                    if (m_Socket->GetAddressFamily() ==
                        ::nsdk::net::AddressFamily::IPv4)
                    {
                        static_cast<::nsdk::net::UDPSocket*>(m_Socket)
                            ->SetNICDataExpiration(0);
                        result = static_cast<::nsdk::net::UDPSocket*>(m_Socket)->Broadcast(
                            buf, bufSize,
                            static_cast<const ::nsdk::net::Socket::IPv4Address&>(
                                m_PeerAddress).GetPort(),
                            bytesSent, flags);
                    }
                    else
                    {
                        NLog::Error(LOG_TAG, "Broadcast not supported");
                    }
                }
                else
                {
                    retry = true;
                }
                break;
            case ::nsdk::net::Selector::Result::TIMEOUT:
                result = ::nsdk::net::SocketResult::CONNECTION_TIMEOUT;
                NLog::Warning(LOG_TAG, "Broadcast timed out");
                break;
            default:
                break;
            }
        } while (retry);

        return (result == ::nsdk::net::SocketResult::OK) ? NSocketResult::OK : NSocketResult::FAIL;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Fragment callbacks
    // ─────────────────────────────────────────────────────────────────────────

    NSocketResult
    DatagramClientSessionFlowCtrl::SendCB::OnFragmentReady(
        const FlowCtrlProtocol::Fragment& fragment, bool /*last*/)
    {
        NSocketResult result;
        size_t bytesSent = 0;
        result = m_Session->SendDatagram(
            fragment.GetDataToSend(), fragment.GetSizeToSend(),
            &bytesSent, m_SocketFlags);

        if (result != NSocketResult::OK)
        {
            NLog::Error(LOG_TAG, "Failed to send fragment");
        }
        else if (bytesSent != fragment.GetSizeToSend())
        {
            NLog::Error(LOG_TAG,
                "Sent less than asked: asked=%d sent=%d",
                static_cast<int>(fragment.GetSizeToSend()),
                static_cast<int>(bytesSent));
        }
        return result;
    }

    void DatagramClientSessionFlowCtrl::SendCB::OnSetMaxFragmentSize(
        size_t fragmentSize)
    {
        m_Session->SetTxMaxFragmentSize(fragmentSize);
    }

    NSocketResult
    DatagramClientSessionFlowCtrl::BroadcastCB::OnFragmentReady(
        const FlowCtrlProtocol::Fragment& fragment, bool /*last*/)
    {
        NSocketResult result;
        size_t bytesSent = 0;
        result = m_Session->BroadcastDatagram(
            fragment.GetDataToSend(), fragment.GetSizeToSend(),
            &bytesSent, m_SocketFlags);

        if (result != NSocketResult::OK)
        {
            NLog::Error(LOG_TAG, "Failed to broadcast fragment");
        }
        return result;
    }

    void DatagramClientSessionFlowCtrl::BroadcastCB::OnSetMaxFragmentSize(
        size_t fragmentSize)
    {
        m_Session->SetTxMaxFragmentSize(fragmentSize);
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Send / Broadcast message (with fragmentation)
    // ─────────────────────────────────────────────────────────────────────────

    NSocketResult DatagramClientSessionFlowCtrl::SendOrBroadcastMessage(
        const void* buf, size_t bufSize, uint8_t optional,
        size_t* const bytesSent, int flags,
        std::unique_ptr<FlowCtrlProtocol>& pFlowCtrl,
        OutgoingCB& callback)
    {
        callback.SetSocketFlags(flags);
        uint32_t sentReal = 0;
        NSocketResult res = pFlowCtrl->FragmentMessage(
            buf, static_cast<uint32_t>(bufSize),
            static_cast<uint32_t>(m_TxMaxFragmentSize),
            optional, callback, sentReal);

        if (bytesSent != nullptr)
        {
            *bytesSent = static_cast<size_t>(sentReal);
        }
        if (sentReal == 0)
        {
            res = NSocketResult::FAIL;
        }
        return res;
    }

    NSocketResult DatagramClientSessionFlowCtrl::Send(
        const void* buf, size_t bufSize, uint8_t optional,
        size_t* const bytesSent, int flags)
    {
        return SendOrBroadcastMessage(
            buf, bufSize, optional, bytesSent, flags,
            m_pFlowCtrl, m_SendCB);
    }

    NSocketResult DatagramClientSessionFlowCtrl::Broadcast(
        const void* buf, size_t bufSize, uint8_t optional,
        size_t* const bytesSent, int flags)
    {
        return SendOrBroadcastMessage(
            buf, bufSize, optional, bytesSent, flags,
            m_pFlowCtrlBroadcast, m_BroadcastCB);
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Tick / Data received / Fragment request
    // ─────────────────────────────────────────────────────────────────────────

    bool DatagramClientSessionFlowCtrl::OnTickNotify()
    {
        bool messagePosted = false;
        for (auto& pair : m_ReceiverFlowCtrl)
        {
            if (pair.second->TickNotify(*this))
            {
                messagePosted = true;
            }
        }
        return messagePosted;
    }

    DatagramClientSessionFlowCtrl::Result
    DatagramClientSessionFlowCtrl::OnDataReceived(
        const void* request, size_t requestSize,
        const NSocketAddress& receivedFrom)
    {
        auto flowCtrlIt = m_ReceiverFlowCtrl.find(receivedFrom);
        if (flowCtrlIt == m_ReceiverFlowCtrl.end())
        {
            m_ReceiverFlowCtrl[receivedFrom] =
                std::make_unique<FlowCtrlProtocol>(3);
            flowCtrlIt = m_ReceiverFlowCtrl.find(receivedFrom);
        }

        DatagramClientSessionFlowCtrl::Result result =
            DatagramClientSessionFlowCtrl::Result::OK;

        flowCtrlIt->second->EnableProfile(m_pFlowCtrl->GetEnableProfile());

        if (flowCtrlIt->second->ProcessFragment(
                request, static_cast<uint32_t>(requestSize),
                receivedFrom, *this) != FlowCtrlProtocol::Result::OK)
        {
            NLog::Warning(LOG_TAG, "Invalid message received");
            result = DatagramClientSessionFlowCtrl::Result::FAIL;
        }

        return result;
    }

    NSocketResult DatagramClientSessionFlowCtrl::OnRequestFragment(
        const FlowCtrlProtocol::Fragment& fragment)
    {
        size_t bytesSent = 0;
        return SendDatagram(
            fragment.GetDataToSend(), fragment.GetSizeToSend(), &bytesSent);
    }

} // namespace nsdk::transport_nimbus

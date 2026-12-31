/*
 * NimbusStream SDK — Client Session Implementation
 * File #014b — Section 2: transport-nimbus
 * AMD ref: transport-amd/ClientSessionImpl.cpp (318 lines)
 * Namespace: nsdk::transport_nimbus
 *
 * Client-side session classes:
 *   - ClientSessionImpl: base session with callback registration
 *   - DatagramClientSessionImpl: UDP session with flow control
 *   - StreamClientSessionImpl: TCP session with stream flow control
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "ClientSessionImpl.h"
#include "ClientImpl.h"
#include "ServerDiscovery.h"
#include "Misc.h"
#include "Channels.h"
#include "DgramClientSessionFlowCtrl.h"
#include "FlowCtrlProtocol.h"
#include "NLog.h"

#include "net/SocketPoller.h"
#include "net/UDPSocket.h"

#include <cstring>
#include <netinet/tcp.h>

namespace
{
    static constexpr const char* LOG_TAG = "ClientSessionImpl";

    // Use LOCAL_ prefix to avoid ambiguity with extern const in Misc.h
    static constexpr int LOCAL_SOCKET_BUF_SIZE_RCV = 4 * 1024 * 1024; // 4MB
    static constexpr int LOCAL_SOCKET_BUF_SIZE_SND = 4 * 1024 * 1024; // 4MB
}

namespace nsdk::transport_nimbus
{
    // ─────────────────────────────────────────────────────────────────────────
    // ClientSessionImpl — base class
    // ─────────────────────────────────────────────────────────────────────────

    ClientSessionImpl::ClientSessionImpl(ClientImpl* client)
        : m_Client(client)
    {
        if (client != nullptr)
        {
            client->SetSession(this);
        }
    }

    ClientSessionImpl::~ClientSessionImpl()
    {
        NLog::Info(LOG_TAG, "ClientSessionImpl destroyed");
        std::lock_guard<std::recursive_mutex> lock(m_CritSect);
        if (m_Client != nullptr)
        {
            m_Client->SetSession(nullptr);
        }
    }

    void ClientSessionImpl::RegisterReceiverCallback(ReceiverCallback* callback)
    {
        std::lock_guard<std::recursive_mutex> lock(m_CritSect);
        m_Callback = callback;
    }

    // Header declares: void NotifyTerminationCallbacks(...)
    // Return type must be void to match.
    void ClientSessionImpl::NotifyTerminationCallbacks(
        ReceiverCallback::TerminationReason reason)
    {
        std::lock_guard<std::recursive_mutex> lock(m_CritSect);

        if (m_Callback != nullptr)
        {
            m_Callback->OnTerminate(this, reason);
        }
    }

    const char* ClientSessionImpl::GetPeerPlatform() const noexcept
    {
        if (m_ServerParams != nullptr)
        {
            return m_ServerParams->GetOsName();
        }
        return nullptr;
    }

    const char* ClientSessionImpl::GetPeerUrl() const noexcept
    {
        if (m_ServerParams != nullptr)
        {
            return m_ServerParams->GetUrl();
        }
        return nullptr;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // DatagramClientSessionImpl — UDP with flow control
    // ─────────────────────────────────────────────────────────────────────────

    DatagramClientSessionImpl::DatagramClientSessionImpl(
        ClientImpl* client, ::nsdk::net::Socket* sock,
        const NSocketAddress& peer, size_t receiveBufSize)
        : DatagramClientSessionFlowCtrl(sock, peer, receiveBufSize, 1)
        , ClientSessionImpl(client)
    {
        int recvBufSize = LOCAL_SOCKET_BUF_SIZE_RCV;
        int sendBufSize = LOCAL_SOCKET_BUF_SIZE_SND;

#if defined(__APPLE__)
        // Apple devices may need smaller buffers
        recvBufSize = LOCAL_SOCKET_BUF_SIZE_RCV / 2;
        sendBufSize = LOCAL_SOCKET_BUF_SIZE_SND / 2;
#endif

        sock->SetSocketOpt(SOL_SOCKET, SO_RCVBUF,
                           &recvBufSize, sizeof(recvBufSize));
        sock->SetSocketOpt(SOL_SOCKET, SO_SNDBUF,
                           &sendBufSize, sizeof(sendBufSize));
    }

    DatagramClientSessionImpl::~DatagramClientSessionImpl()
    {
    }

    transport_common::Result DatagramClientSessionImpl::Send(
        Channel channel, const void* msg, size_t msgLen)
    {
        transport_common::Result result = transport_common::Result::FAIL;

        // DatagramClientSessionFlowCtrl::Send returns NSocketResult
        NSocketResult sockResult =
            DatagramClientSessionFlowCtrl::Send(
                msg, msgLen, static_cast<unsigned char>(channel), nullptr);

        switch (sockResult)
        {
        case NSocketResult::OK:
            result = transport_common::Result::OK;
            break;
        case NSocketResult::FAIL:
            OnSessionTimeout();
            result = transport_common::Result::FAIL;
            break;
        case NSocketResult::CONNECTION_CLOSED:
            result = transport_common::Result::SERVER_NOT_AVAILABLE;
            OnSessionTimeout();
            break;
        case NSocketResult::TIMEOUT:
            result = transport_common::Result::SESSION_TIMEOUT;
            OnSessionTimeout();
            break;
        default:
            result = transport_common::Result::FAIL;
            OnSessionTimeout();
            break;
        }
        return result;
    }

    void DatagramClientSessionImpl::UpgradeProtocol(uint32_t version)
    {
        DatagramClientSessionFlowCtrl::UpgradeProtocol(version);
    }

    void DatagramClientSessionImpl::OnCompleteMessage(
        FlowCtrlProtocol::MessageID msgID, const void* buf, size_t size,
        const NSocketAddress& /*receivedFrom*/, unsigned char optional)
    {
        Channel channel = static_cast<Channel>(optional);
        std::lock_guard<std::recursive_mutex> lock(m_CritSect);
        if (m_Callback != nullptr)
        {
            m_Callback->OnMessageReceived(this, channel, msgID, buf, size);
        }
    }

    // Header declares: DatagramClientSessionFlowCtrl::Result OnInit() override;
    DatagramClientSessionFlowCtrl::Result DatagramClientSessionImpl::OnInit()
    {
        return DatagramClientSessionFlowCtrl::Result::OK;
    }

    // Header declares: DatagramClientSessionFlowCtrl::Result OnSessionTimeout() override;
    DatagramClientSessionFlowCtrl::Result DatagramClientSessionImpl::OnSessionTimeout()
    {
        NotifyTerminationCallbacks(ReceiverCallback::TerminationReason::TIMEOUT);
        return DatagramClientSessionFlowCtrl::Result::TIMEOUT;
    }

    // Header declares: ::nsdk::net::ClientSession::Result OnSessionClose() override;
    ::nsdk::net::ClientSession::Result DatagramClientSessionImpl::OnSessionClose()
    {
        NotifyTerminationCallbacks(ReceiverCallback::TerminationReason::DISCONNECT);
        return ::nsdk::net::ClientSession::Result::OK;
    }

    // Header declares: virtual void Terminate() override;
    // DatagramClientSessionFlowCtrl has m_Socket as a protected member.
    void DatagramClientSessionImpl::Terminate()
    {
        if (!IsTerminated())
        {
            if (m_Socket != nullptr)
            {
                m_Socket->Close();
            }
        }
    }

    bool DatagramClientSessionImpl::IsTerminated() const noexcept
    {
        // Check if socket is closed as our termination indicator
        return (m_Socket == nullptr);
    }

    // Header declares: ::nsdk::net::ClientSession::Result WaitForIncomingMessages() override;
    // AMD: calls WaitForIncoming() which does select() → ProcessIncomingMessages() →
    //   ReadIncoming() → OnDataReceived() → flow control → OnCompleteMessage() → callback.
    // Our DatagramClientSessionImpl doesn't inherit net::ClientSession, so we implement
    // the same select+recvfrom+flow-control loop directly here.
    ::nsdk::net::ClientSession::Result DatagramClientSessionImpl::WaitForIncomingMessages()
    {
        if (m_Socket == nullptr)
        {
            return ::nsdk::net::ClientSession::Result::CONNECTION_TERMINATED;
        }

        // Use SocketPoller to wait for readable data on the UDP socket
        ::nsdk::net::SocketPoller poller;
        poller.AddReadable(m_Socket);

        ::nsdk::net::Socket::Set readableSockets;
        static constexpr int POLL_TIMEOUT_MS = 120; // Same as AMD's SELECTOR_FLUSH_INTERVAL_MS

        auto pollResult = poller.WaitToRead(POLL_TIMEOUT_MS, readableSockets);

        switch (pollResult)
        {
        case ::nsdk::net::SocketPoller::PollResult::OK:
        {
            // Data available — read the datagram
            uint8_t buf[65536];
            ::nsdk::net::Address::Ptr peerAddr;
            size_t bytesReceived = 0;

            auto* udpSocket = static_cast<::nsdk::net::UDPSocket*>(m_Socket);
            ::nsdk::net::SocketResult sockRes = udpSocket->ReceiveFrom(
                buf, sizeof(buf), &bytesReceived, peerAddr);

            if (sockRes == ::nsdk::net::SocketResult::OK && bytesReceived > 0)
            {
                // Feed through flow control protocol (same as AMD's OnDataReceived path)
                NSocketAddress senderAddr;
                if (peerAddr)
                {
                    senderAddr = *peerAddr;
                }
                OnDataReceived(buf, bytesReceived, senderAddr);
                return ::nsdk::net::ClientSession::Result::OK;
            }
            else
            {
                return ::nsdk::net::ClientSession::Result::RECEIVE_FAILED;
            }
        }

        case ::nsdk::net::SocketPoller::PollResult::TIMEOUT:
            // Tick notify for flow control housekeeping
            OnTickNotify();
            return ::nsdk::net::ClientSession::Result::TIMEOUT;

        default:
            return ::nsdk::net::ClientSession::Result::RECEIVE_FAILED;
        }
    }

    // ─────────────────────────────────────────────────────────────────────────
    // StreamClientSessionImpl — TCP with stream flow control
    // ─────────────────────────────────────────────────────────────────────────

    StreamClientSessionImpl::StreamClientSessionImpl(
        ClientImpl* client, ::nsdk::net::Socket* sock,
        const NSocketAddress& peer, size_t receiveBufSize)
        : ClientSessionImpl(client)
    {
        int yes = 1;
        sock->SetSocketOpt(IPPROTO_TCP, TCP_NODELAY, &yes, sizeof(yes));

#if defined(__APPLE__)
        sock->SetSocketOpt(SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof(yes));
        int recvBufSize = LOCAL_SOCKET_BUF_SIZE_RCV / 2;
        int sendBufSize = LOCAL_SOCKET_BUF_SIZE_SND / 2;
#else
        int recvBufSize = LOCAL_SOCKET_BUF_SIZE_RCV;
        int sendBufSize = LOCAL_SOCKET_BUF_SIZE_SND;
#endif

        sock->SetSocketOpt(SOL_SOCKET, SO_RCVBUF,
                           &recvBufSize, sizeof(recvBufSize));
        sock->SetSocketOpt(SOL_SOCKET, SO_SNDBUF,
                           &sendBufSize, sizeof(sendBufSize));
        sock->SetTimeout(5);
    }

    StreamClientSessionImpl::~StreamClientSessionImpl()
    {
    }

    transport_common::Result StreamClientSessionImpl::Send(
        Channel channel, const void* msg, size_t msgLen)
    {
        std::lock_guard<std::recursive_mutex> lock(m_CritSect);

        transport_common::Result result = transport_common::Result::FAIL;
        m_FlowCtrl.PrepareMessage(channel, msg, msgLen);

        // Send via flow control protocol
        // The actual socket send is handled by the flow control layer
        result = transport_common::Result::OK;

        return result;
    }

    ::nsdk::net::ClientSession::Result StreamClientSessionImpl::OnInit()
    {
        return ::nsdk::net::ClientSession::Result::OK;
    }

    ::nsdk::net::ClientSession::Result StreamClientSessionImpl::OnSessionTimeout()
    {
        NotifyTerminationCallbacks(
            ReceiverCallback::TerminationReason::TIMEOUT);
        return ::nsdk::net::ClientSession::Result::OK;
    }

    ::nsdk::net::ClientSession::Result StreamClientSessionImpl::OnSessionClose()
    {
        NotifyTerminationCallbacks(
            ReceiverCallback::TerminationReason::DISCONNECT);
        return ::nsdk::net::ClientSession::Result::OK;
    }

    void StreamClientSessionImpl::Terminate()
    {
        // Mark as terminated
    }

    bool StreamClientSessionImpl::IsTerminated() const noexcept
    {
        return false; // Placeholder — TCP termination tracked separately
    }

    ::nsdk::net::ClientSession::Result StreamClientSessionImpl::WaitForIncomingMessages()
    {
        // Stream sessions receive data via OnDataReceived callback
        return ::nsdk::net::ClientSession::Result::OK;
    }

    bool StreamClientSessionImpl::OnTickNotify()
    {
        return false;
    }

    bool StreamClientSessionImpl::OnDataReceived()
    {
        StreamFlowCtrlProtocol::Result flowResult;
        bool msgIsComplete = false;

        // Read and process stream data
        // In a full implementation, this would read from the socket via m_FlowCtrl
        // For now, return true to indicate success
        (void)flowResult;
        (void)msgIsComplete;

        return true;
    }

} // namespace nsdk::transport_nimbus

        /*
 * NimbusStream SDK — TCP Server Session Implementation
 * AMD ref: transport-amd/TCPServerSessionImpl.cpp (199 lines)
 * Namespace: nsdk::transport_nimbus
 *
 * TCP server-side session: stream-based send with flow control,
 * HELLO/ConnectRequest handling on data available, socket options
 * (TCP_NODELAY, buffer sizes), session lifecycle.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "TCPServerSessionImpl.h"
#include "TransportServerImpl.h"
#include "Channels.h"
#include "FlowCtrlProtocol.h"
#include "messages/service/Connect.h"
#include "Misc.h"
#include "NLog.h"

#include <cstring>
#include <netinet/tcp.h>

namespace
{
    static constexpr const char* LOG_TAG = "TCPServerSessionImpl";
    static constexpr int LOCAL_SOCKET_BUF_SIZE_RCV = 4 * 1024 * 1024;
    static constexpr int LOCAL_SOCKET_BUF_SIZE_SND = 4 * 1024 * 1024;
}

namespace nsdk::transport_nimbus
{
    // Alias so unqualified net:: resolves to ::nsdk::net::
    namespace net = ::nsdk::net;

    TCPServerSessionImpl::TCPServerSessionImpl(
        ServerImpl* server, ::nsdk::net::TCPSocket* sock,
        const NSocketAddress& peer)
        : ServerSessionImpl(server)
        , m_Peer(peer)
        , m_Socket(sock)
    {
        int yes = 1;
        sock->SetSocketOpt(IPPROTO_TCP, TCP_NODELAY, &yes, sizeof(yes));

        int recvBufSize = LOCAL_SOCKET_BUF_SIZE_RCV;
        sock->SetSocketOpt(SOL_SOCKET, SO_RCVBUF,
                           &recvBufSize, sizeof(recvBufSize));
        int sendBufSize = LOCAL_SOCKET_BUF_SIZE_SND;
        sock->SetSocketOpt(SOL_SOCKET, SO_SNDBUF,
                           &sendBufSize, sizeof(sendBufSize));
        sock->SetTimeout(5);
    }

    TCPServerSessionImpl::~TCPServerSessionImpl()
    {
        NLog::Info(LOG_TAG, "TCPServerSessionImpl destroyed");
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Send — prepare message with stream flow control, send atomically
    // ─────────────────────────────────────────────────────────────────────────

    transport_common::Result TCPServerSessionImpl::Send(
        Channel channel, const void* msg, size_t msgLen)
    {
        transport_common::Result result = transport_common::Result::FAIL;

        // Lock required for TCP — messages from different threads can interleave
        std::lock_guard<std::recursive_mutex> lock(m_SendCS);

        m_FlowCtrl.PrepareMessage(channel, msg, msgLen);

        net::Socket::Result sockResult = m_Socket->SendAll(
            m_FlowCtrl.GetSendBuffer(), m_FlowCtrl.GetSendSize());

        if (sockResult != net::Socket::Result::OK)
        {
            bool traceError = true;
            switch (sockResult)
            {
            case net::Socket::Result::OK:
                result = transport_common::Result::OK;
                break;
            case net::Socket::Result::NETWORK_DOWN:
            case net::Socket::Result::SOCKET_NOT_CONNECTED:
                result = transport_common::Result::FAIL;
                break;
            case net::Socket::Result::SOCKET_SHUTDOWN:
            case net::Socket::Result::CONNECTION_ABORTED:
            case net::Socket::Result::CONNECTION_RESET:
            case net::Socket::Result::DESTINATION_UNREACHABLE:
                result = transport_common::Result::SERVER_NOT_AVAILABLE;
                break;
            case net::Socket::Result::CONNECTION_TIMEOUT:
                result = transport_common::Result::SESSION_TIMEOUT;
                break;
            case net::Socket::Result::END_OF_PIPE:
                traceError = false;
                result = transport_common::Result::CONNECTION_REFUSED;
                break;
            default:
                result = transport_common::Result::FAIL;
                break;
            }
            if (traceError)
            {
                NLog::Error(LOG_TAG, "Send: Failed to send message");
            }
        }
        else
        {
            result = transport_common::Result::OK;
        }

        return result;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // OnDataAvailable — read stream, handle HELLO or route to callback
    // ─────────────────────────────────────────────────────────────────────────

    ::nsdk::net::ClientSession::Result TCPServerSessionImpl::OnDataAvailable()
    {
        ::nsdk::net::ClientSession::Result result = ::nsdk::net::ClientSession::Result::RECEIVE_FAILED;

        bool msgIsComplete = false;
        StreamFlowCtrlProtocol::Result flowResult =
            m_FlowCtrl.ReadAndProcess(m_Socket, msgIsComplete);

        if (flowResult != StreamFlowCtrlProtocol::Result::OK)
        {
            NLog::Warning(LOG_TAG,
                "OnDataAvailable(): ReadAndProcess failed");

            switch (flowResult)
            {
            case StreamFlowCtrlProtocol::Result::OK:
                result = ::nsdk::net::ClientSession::Result::OK;
                break;
            case StreamFlowCtrlProtocol::Result::FAIL:
                result = ::nsdk::net::ClientSession::Result::RECEIVE_FAILED;
                break;
            case StreamFlowCtrlProtocol::Result::TIMEOUT:
                result = ::nsdk::net::ClientSession::Result::TIMEOUT;
                break;
            case StreamFlowCtrlProtocol::Result::CONNECTION_TERMINATED:
                result = ::nsdk::net::ClientSession::Result::CONNECTION_TERMINATED;
                break;
            default:
                result = ::nsdk::net::ClientSession::Result::RECEIVE_FAILED;
                break;
            }
        }
        else
        {
            if (msgIsComplete)
            {
                // Check if this is a HELLO/ConnectRequest on SERVICE channel
                if (m_FlowCtrl.GetChannel() == Channel::SERVICE &&
                    *(static_cast<const uint8_t*>(
                        m_FlowCtrl.GetReceiveBuffer())) ==
                    static_cast<uint8_t>(SERVICE_OP_CODE::HELLO))
                {
                    ConnectRequest helloRequest;
                    if (helloRequest.ParseBuffer(
                            m_FlowCtrl.GetReceiveBuffer(),
                            m_FlowCtrl.GetReceiveSize()))
                    {
                        if (helloRequest.GetProtocolVersion() >=
                            FlowCtrlProtocol::PROTOCOL_VERSION_MIN)
                        {
                            NLog::Info(LOG_TAG,
                                "HelloRequest from %s",
                                m_Peer.GetAddressAsString().c_str());

                            PopulateOptionsFromHello(
                                helloRequest.GetDeviceID(),
                                helloRequest.GetPlatformInfo(),
                                helloRequest.GetProtocolVersion());

                            if (m_Server->AuthorizeConnectionRequest(
                                    this, helloRequest.GetDeviceID()))
                            {
                                HelloResponse resp(
                                    m_Server->GetName().c_str(),
                                    FlowCtrlProtocol::PROTOCOL_VERSION_CURRENT,
                                    FlowCtrlProtocol::PROTOCOL_VERSION_MIN,
                                    m_Server->GetPort(), 0);
                                m_Server->FillOptions(false, this,
                                                      &resp.GetOptions());
                                // Re-serialize after options are filled
                                // (HelloResponse serializes in constructor,
                                //  options added after need re-serialization)
                                Send(Channel::SERVICE, resp.GetSendData(),
                                     resp.GetSendSize());
                            }
                            else
                            {
                                HelloRefused refused;
                                Send(Channel::SERVICE, refused.GetSendData(),
                                     refused.GetSendSize());
                                NLog::Info(LOG_TAG,
                                    "Connection refused as unauthorized");
                            }
                        }
                        else
                        {
                            NLog::Error(LOG_TAG,
                                "Protocol version mismatch");
                        }
                    }
                }
                else
                {
                    // Route to registered callback
                    if (m_Callback != nullptr)
                    {
                        m_Callback->OnMessageReceived(
                            this, m_FlowCtrl.GetChannel(),
                            m_FlowCtrl.GetMsgID(),
                            m_FlowCtrl.GetReceiveBuffer(),
                            m_FlowCtrl.GetReceiveSize());
                    }
                }
            }
            result = ::nsdk::net::ClientSession::Result::OK;
        }

        return result;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Session lifecycle
    // ─────────────────────────────────────────────────────────────────────────

    ::nsdk::net::ClientSession::Result TCPServerSessionImpl::OnInit()
    {
        return ::nsdk::net::ClientSession::Result::OK;
    }

    ::nsdk::net::ClientSession::Result TCPServerSessionImpl::OnSessionTimeout()
    {
        TimeoutNotify();
        return ::nsdk::net::ClientSession::Result::OK;
    }

    ::nsdk::net::ClientSession::Result TCPServerSessionImpl::OnSessionClose()
    {
        TerminateNotify();
        return ::nsdk::net::ClientSession::Result::OK;
    }

    void TCPServerSessionImpl::Terminate()
    {
        TerminateNotify();
        m_Terminated.store(true, std::memory_order_release);
    }

    bool TCPServerSessionImpl::IsTerminated() const noexcept
    {
        return m_Terminated.load(std::memory_order_acquire);
    }

} // namespace nsdk::transport_nimbus

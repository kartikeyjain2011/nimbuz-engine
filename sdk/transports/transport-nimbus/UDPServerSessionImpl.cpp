/*
 * NimbusStream SDK — UDP Server Session Implementation
 * AMD ref: transport-amd/UDPServerSessionImpl.cpp (271 lines)
 * Namespace: nsdk::transport_nimbus
 *
 * UDP server-side session: message fragmentation via FlowCtrlProtocol,
 * selector-based non-blocking send, HELLO/ConnectRequest handling,
 * protocol version negotiation, datagram monitoring properties.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "UDPServerSessionImpl.h"
#include "TransportServerImpl.h"
#include "Channels.h"
#include "DgramClientSessionFlowCtrl.h"
#include "FlowCtrlProtocol.h"
#include "messages/service/Connect.h"
#include "Misc.h"
#include "NLog.h"

#include <sstream>
#include <cstring>

namespace
{
    static constexpr const char* LOG_TAG = "UDPServerSessionImpl";

    // Datagram monitoring property keys
    static constexpr const char* DATAGRAM_MSG_INTERVAL           = "DGramInterval";
    static constexpr const char* DATAGRAM_LOST_MSG_THRESHOLD     = "DGramLostMsgCountThreshold";
    static constexpr const char* DATAGRAM_TURNING_POINT_THRESHOLD = "DGramDecisionThreshold";
}

namespace nsdk::transport_nimbus
{
    // NDatagramSocket is forward-declared in the header; alias it to net::UDPSocket
    using NDatagramSocket = ::nsdk::net::UDPSocket;

    UDPServerSessionImpl::UDPServerSessionImpl(
        ServerImpl* server, std::shared_ptr<NDatagramSocket> sock,
        const NSocketAddress& peer, uint32_t configMaxFragmentSize)
        : ServerSessionImpl(server)
        , m_Socket(sock)
        , m_ClientAddr(peer)
        , m_TxMaxFragmentSize(configMaxFragmentSize)
        , m_RxMaxFragmentSize(FlowCtrlProtocol::UDP_MSS_SIZE)
        , m_SeqNum(0)
    {
        if (configMaxFragmentSize < FlowCtrlProtocol::UDP_MSS_SIZE)
        {
            NLog::Error(LOG_TAG,
                "DatagramSize smaller than minimum MSS, resetting to max");
            m_TxMaxFragmentSize = FlowCtrlProtocol::MAX_DATAGRAM_SIZE;
        }

        m_pFlowCtrl = std::make_unique<FlowCtrlProtocol>(
            FlowCtrlProtocol::PROTOCOL_VERSION_CURRENT);
        m_Socket->SetTimeout(5);
    }

    UDPServerSessionImpl::~UDPServerSessionImpl()
    {
        NLog::Info(LOG_TAG, "UDPServerSessionImpl destroyed");
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Send — fragment message and transmit via UDP
    // ─────────────────────────────────────────────────────────────────────────

    transport_common::Result UDPServerSessionImpl::Send(
        Channel channel, const void* msg, size_t msgLen)
    {
        uint32_t sent = 0;
        NSocketResult res = m_pFlowCtrl->FragmentMessage(
            msg, static_cast<uint32_t>(msgLen),
            static_cast<uint32_t>(m_TxMaxFragmentSize),
            static_cast<unsigned char>(channel), *this, sent);

        return (res == NSocketResult::OK)
            ? transport_common::Result::OK
            : transport_common::Result::FAIL;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Session lifecycle overrides
    // ─────────────────────────────────────────────────────────────────────────

    ::nsdk::net::ClientSession::Result UDPServerSessionImpl::OnInit()
    {
        return ::nsdk::net::ClientSession::Result::OK;
    }

    bool UDPServerSessionImpl::OnTickNotify()
    {
        return m_pFlowCtrl->TickNotify(*this);
    }

    NSocketResult UDPServerSessionImpl::OnFragmentReady(
        const FlowCtrlProtocol::Fragment& fragment, bool /*last*/)
    {
        size_t bytesSent = 0;
        NSocketResult res = SendRaw(fragment.GetDataToSend(), fragment.GetSizeToSend(),
                       &bytesSent, 0);
        return res;
    }

    void UDPServerSessionImpl::OnSetMaxFragmentSize(size_t fragmentSize)
    {
        m_TxMaxFragmentSize = fragmentSize;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Raw UDP send via selector
    // ─────────────────────────────────────────────────────────────────────────

    NSocketResult UDPServerSessionImpl::SendRaw(
        const void* buf, size_t size, size_t* const bytesSent, int flags)
    {
        if (m_Socket == nullptr)
        {
            return NSocketResult::FAIL;
        }

        ::nsdk::net::SocketResult sockRes = m_Socket->SendTo(buf, size, m_ClientAddr, bytesSent, flags);
        return (sockRes == ::nsdk::net::SocketResult::OK) ? NSocketResult::OK : NSocketResult::FAIL;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Data received — process fragments, handle HELLO/ConnectRequest
    // ─────────────────────────────────────────────────────────────────────────

    ::nsdk::net::ClientSession::Result UDPServerSessionImpl::OnDataReceived(
        const void* request, size_t requestSize,
        const NSocketAddress& receivedFrom)
    {
        ::nsdk::net::ClientSession::Result result = ::nsdk::net::ClientSession::Result::OK;

        if (m_pFlowCtrl->ProcessFragment(
                request, static_cast<uint32_t>(requestSize),
                receivedFrom, *this, this) != FlowCtrlProtocol::Result::OK)
        {
            NLog::Warning(LOG_TAG, "Invalid message received");
            result = ::nsdk::net::ClientSession::Result::RECEIVE_FAILED;
        }

        return result;
    }

    ::nsdk::net::ClientSession::Result UDPServerSessionImpl::OnSessionTimeout()
    {
        TimeoutNotify();
        return ::nsdk::net::ClientSession::Result::OK;
    }

    ::nsdk::net::ClientSession::Result UDPServerSessionImpl::OnSessionClose()
    {
        return ::nsdk::net::ClientSession::Result::OK;
    }

    void UDPServerSessionImpl::Terminate()
    {
        TerminateNotify();
        m_Terminated.store(true, std::memory_order_release);
    }

    void UDPServerSessionImpl::UpgradeProtocol(uint32_t version)
    {
        m_pFlowCtrl->UpgradeProtocol(version);
    }

    bool UDPServerSessionImpl::IsTerminated() const noexcept
    {
        return m_Terminated.load(std::memory_order_acquire);
    }

    // ─────────────────────────────────────────────────────────────────────────
    // OnCompleteMessage — full message reassembled from fragments
    //
    // Header declares: void OnCompleteMessage(FlowCtrlProtocol::MessageID,
    //   const void*, size_t, const NSocketAddress&, uint8_t) override;
    // NSocketAddress = ::nsdk::net::Address
    // ─────────────────────────────────────────────────────────────────────────

    void UDPServerSessionImpl::OnCompleteMessage(
        FlowCtrlProtocol::MessageID msgID, const void* buf, size_t size,
        const NSocketAddress& receivedFrom, unsigned char optional)
    {
        uint8_t optCode = *(static_cast<const uint8_t*>(buf));
        Channel channel = static_cast<Channel>(optional);

        if (channel == Channel::SERVICE)
        {
            switch (static_cast<SERVICE_OP_CODE>(optCode))
            {
            case SERVICE_OP_CODE::HELLO:
            {
                ConnectRequest helloRequest;
                NLog::Debug(LOG_TAG, "Received ConnectRequest");

                if (helloRequest.ParseBuffer(buf, size))
                {
                    ::nsdk::net::IPv4Address peer(receivedFrom);
                    std::string userIP = peer.GetAddressAsString();
                    m_PeerPlatform = helloRequest.GetPlatformInfo();

                    uint32_t supportedVersion =
                        m_pFlowCtrl->MaxSupportedVersion(
                            FlowCtrlProtocol::PROTOCOL_VERSION_MIN,
                            FlowCtrlProtocol::PROTOCOL_VERSION_CURRENT,
                            helloRequest.GetMinProtocolVersion(),
                            helloRequest.GetProtocolVersion());

                    if (supportedVersion !=
                        static_cast<uint32_t>(FlowCtrlProtocol::PROTOCOL_VERSION_UNSUPPORTED))
                    {
                        UpgradeProtocol(supportedVersion);

                        // ServerSessionImpl::PopulateOptionsFromHello takes
                        // (clientID, platform, protocolVersion)
                        ServerSessionImpl::PopulateOptionsFromHello(
                            helloRequest.GetDeviceID(),
                            helloRequest.GetPlatformInfo(),
                            supportedVersion);

                        if (m_Server->AuthorizeConnectionRequest(
                                this, helloRequest.GetDeviceID()))
                        {
                            // Build HelloResponse using our API:
                            // (serverName, osName, videoCodecs, audioCodecs,
                            //  protocolVersion, encryption, datagramSize, sessionHandle)
                            std::vector<VideoCodec> videoCodecs;
                            std::vector<AudioCodec> audioCodecs;

                            // Negotiate datagram size
                            size_t datagramSize = m_RxMaxFragmentSize;
                            if (helloRequest.GetMaxDatagramSize() > 0 &&
                                helloRequest.GetMaxDatagramSize() < datagramSize)
                            {
                                datagramSize = helloRequest.GetMaxDatagramSize();
                            }

                            HelloResponse resp(
                                m_Server->GetName(),
                                "",  // OS name
                                videoCodecs,
                                audioCodecs,
                                supportedVersion,
                                false,  // encryption
                                datagramSize,
                                m_SessionHandle
                            );

                            // Fill server options (codecs, streams, etc.)
                            m_Server->FillOptions(false, this, nullptr);

                            Send(Channel::SERVICE, resp.GetSendData(),
                                 resp.GetSendSize());
                            NLog::Debug(LOG_TAG,
                                "Sent HelloResponse (max rx: %zu)",
                                m_RxMaxFragmentSize);
                        }
                        else
                        {
                            UpgradeProtocol(supportedVersion);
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
                            "Protocol version mismatch: server=%d min=%d client=%d",
                            FlowCtrlProtocol::PROTOCOL_VERSION_CURRENT,
                            FlowCtrlProtocol::PROTOCOL_VERSION_MIN,
                            helloRequest.GetProtocolVersion());
                    }
                }
                break;
            }
            default:
                if (m_Callback != nullptr)
                {
                    m_Callback->OnMessageReceived(this, channel, msgID,
                                                  buf, size);
                }
                break;
            }
        }
        else
        {
            if (m_Callback != nullptr)
            {
                m_Callback->OnMessageReceived(this, channel, msgID, buf, size);
            }
        }
    }

    // Header declares: NSocketResult OnRequestFragment(const FlowCtrlProtocol::Fragment&) override;
    NSocketResult UDPServerSessionImpl::OnRequestFragment(
        const FlowCtrlProtocol::Fragment& fragment)
    {
        size_t bytesSent = 0;
        return SendRaw(fragment.GetDataToSend(), fragment.GetSizeToSend(),
                       &bytesSent, 0);
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Property change handler — datagram monitoring tuning
    // ─────────────────────────────────────────────────────────────────────────

    void UDPServerSessionImpl::OnPropertyChanged(const char* name)
    {
        if (m_pFlowCtrl == nullptr || m_Server == nullptr)
            return;

        // Use ServerImpl's property storage to get int64 values
        int64_t value = 0;
        if (std::strcmp(name, DATAGRAM_MSG_INTERVAL) == 0)
        {
            if (m_Server->GetProperty(name, &value))
            {
                m_pFlowCtrl->ModifyInterval(value);
            }
        }
        else if (std::strcmp(name, DATAGRAM_LOST_MSG_THRESHOLD) == 0)
        {
            if (m_Server->GetProperty(name, &value))
            {
                m_pFlowCtrl->ModifyLostMsgCountThreshold(value);
            }
        }
        else if (std::strcmp(name, DATAGRAM_TURNING_POINT_THRESHOLD) == 0)
        {
            if (m_Server->GetProperty(name, &value))
            {
                m_pFlowCtrl->ModifyDecisionThreshold(value);
            }
        }
    }

} // namespace nsdk::transport_nimbus

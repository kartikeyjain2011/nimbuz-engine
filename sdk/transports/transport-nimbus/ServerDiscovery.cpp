/*
 * NimbusStream SDK — Server Discovery Implementation
 * File #027b — Section 2: transport-nimbus
 * AMD ref: transport-amd/ServerDiscovery.cpp (274 lines)
 * Namespace: nsdk::transport_nimbus
 *
 * Server discovery: ServerParametersImpl (server descriptor from HELLO response),
 * ServerDiscoverySession (UDP broadcast discovery with timeout),
 * DiscoveryClient (creates discovery sessions).
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "ServerDiscovery.h"
#include "ClientImpl.h"
#include "ClientSessionImpl.h"
#include "DgramClientSessionFlowCtrl.h"
#include "FlowCtrlProtocol.h"
#include "Channels.h"
#include "Misc.h"
#include "NLog.h"

#include <ctime>
#include <cstring>

namespace
{
    static constexpr const char* LOG_TAG = "ServerDiscovery";
    static constexpr time_t DISCOVERY_TIMEOUT = 10; // seconds
}

namespace nsdk::transport_nimbus
{
    // Alias so unqualified net:: resolves to ::nsdk::net::
    namespace net = ::nsdk::net;

    // AMD uses NPropertyStoragePtr; we use ClientImpl* for typed property access
    using OptionsStorage = ClientImpl*;

    // ─────────────────────────────────────────────────────────────────────────
    // ServerParametersImpl — option keys
    // ─────────────────────────────────────────────────────────────────────────

    const char* ServerParametersImpl::OPTION_MICROPHONE          = "Microphone";
    const char* ServerParametersImpl::OPTION_HORIZONTAL_FOV      = "HorizontalFOV";
    const char* ServerParametersImpl::OPTION_VERTICAL_FOV        = "VerticalFOV";
    const char* ServerParametersImpl::OPTION_ENCODER_FRAME_SIZE_EYE = "EncoderSize";
    const char* ServerParametersImpl::OPTION_KEYBOARD            = "KeyboardPresent";
    const char* ServerParametersImpl::OPTION_MOUSE               = "MousePresent";
    const char* ServerParametersImpl::OPTION_TOUCHSCREEN         = "TouchScreenPresent";
    const char* ServerParametersImpl::OPTION_PROFILE_PAYLOAD_SIZE = "ProfileFragmentSize";
    const char* ServerParametersImpl::OPTION_ENCRYPTION          = "Cipher";

    // ─────────────────────────────────────────────────────────────────────────
    // ServerParametersImpl — constructors
    // ─────────────────────────────────────────────────────────────────────────

    ServerParametersImpl::ServerParametersImpl(
        HelloResponse& serverDescriptor, const ::nsdk::net::Url& url)
        : m_Name(serverDescriptor.GetName())
        , m_Url(url.GetUrl())
        , m_Version(serverDescriptor.GetProtocolVersion())
        , m_DatagramSize(serverDescriptor.GetDatagramSize())
        , m_OsName(serverDescriptor.GetOsName())
    {
        // Copy options from HelloResponse into our local map
        for (size_t i = 0; i < serverDescriptor.GetOptionCount(); i++)
        {
            std::string name, value;
            if (serverDescriptor.GetOption(i, name, value))
            {
                m_Options[name] = value;
            }
        }
    }

    ServerParametersImpl::ServerParametersImpl(
        HelloResponse& serverDescriptor,
        const std::string& transport,
        const NSocketAddress& address)
        : m_Name(serverDescriptor.GetName())
        , m_Version(serverDescriptor.GetProtocolVersion())
        , m_DatagramSize(serverDescriptor.GetDatagramSize())
        , m_OsName(serverDescriptor.GetOsName())
    {
        // Copy options
        for (size_t i = 0; i < serverDescriptor.GetOptionCount(); i++)
        {
            std::string name, value;
            if (serverDescriptor.GetOption(i, name, value))
            {
                m_Options[name] = value;
            }
        }

        net::Url srvUrl(
            ::nsdk::net::IPv4Address(address)
                .GetAddressAsString(),
            transport, serverDescriptor.GetPort());
        srvUrl.SetPort(serverDescriptor.GetPort());
        m_Url = srvUrl.GetUrl();
    }

    // ─────────────────────────────────────────────────────────────────────────
    // ServerParametersImpl — accessors
    // ─────────────────────────────────────────────────────────────────────────

    const char* ServerParametersImpl::GetOsName() const { return m_OsName.c_str(); }
    const char* ServerParametersImpl::GetName() const   { return m_Name.c_str(); }
    const char* ServerParametersImpl::GetUrl() const    { return m_Url.c_str(); }
    int32_t     ServerParametersImpl::GetVersion() const { return m_Version; }
    size_t      ServerParametersImpl::GetDatagramSize() const { return m_DatagramSize; }

    bool ServerParametersImpl::GetEncryption() const
    {
        bool encryption = false;
        GetOptionBool(OPTION_ENCRYPTION, encryption);
        return encryption;
    }

    bool ServerParametersImpl::GetOptionBool(const char* name, bool& value) const
    {
        auto it = m_Options.find(name);
        if (it != m_Options.end()) { value = (it->second == "true" || it->second == "1"); return true; }
        return false;
    }

    bool ServerParametersImpl::GetOptionUInt32(const char* name, uint32_t& value) const
    {
        auto it = m_Options.find(name);
        if (it != m_Options.end()) { try { value = static_cast<uint32_t>(std::stoul(it->second)); return true; } catch (...) {} }
        return false;
    }

    bool ServerParametersImpl::GetOptionInt32(const char* name, int32_t& value) const
    {
        auto it = m_Options.find(name);
        if (it != m_Options.end()) { try { value = std::stoi(it->second); return true; } catch (...) {} }
        return false;
    }

    bool ServerParametersImpl::GetOptionInt64(const char* name, int64_t& value) const
    {
        auto it = m_Options.find(name);
        if (it != m_Options.end()) { try { value = std::stoll(it->second); return true; } catch (...) {} }
        return false;
    }

    bool ServerParametersImpl::GetOptionFloat(const char* name, float& value) const
    {
        auto it = m_Options.find(name);
        if (it != m_Options.end()) { try { value = std::stof(it->second); return true; } catch (...) {} }
        return false;
    }

    bool ServerParametersImpl::GetOptionSize(const char* name, NSize& value) const
    {
        (void)name; (void)value; return false; // Complex types stored as JSON strings — parse if needed
    }

    bool ServerParametersImpl::GetOptionRect(const char* name, NRect& value) const
    {
        (void)name; (void)value; return false;
    }

    bool ServerParametersImpl::GetOptionRate(const char* name, NRate& value) const
    {
        (void)name; (void)value; return false;
    }

    bool ServerParametersImpl::GetOptionString(const char* name, std::string& value) const
    {
        auto it = m_Options.find(name);
        if (it != m_Options.end()) { value = it->second; return true; }
        return false;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // ServerDiscoverySession
    // ─────────────────────────────────────────────────────────────────────────

    ServerDiscoverySession::ServerDiscoverySession(
        const std::string& deviceID, net::Socket* sock,
        const NSocketAddress& peer, size_t receiveBufSize,
        ServerParametersImpl::Collection& servers, unsigned short /*port*/)
        : DatagramClientSessionFlowCtrl(sock, peer, receiveBufSize, DISCOVERY_TIMEOUT)
        , m_Servers(servers)
        , m_ClientDeviceID(deviceID)
        , m_ReceiveBufSize(receiveBufSize)
    {
        m_PeerAddress = peer;
    }

    DatagramClientSessionFlowCtrl::Result
    ServerDiscoverySession::EnumerateServers(
        ServerEnumCallback* callback, size_t* size,
        OptionsStorage options)
    {
        DatagramClientSessionFlowCtrl::Result res =
            DatagramClientSessionFlowCtrl::Result::OK;
        m_LastResult = DatagramClientSessionFlowCtrl::Result::OK;

        DiscoveryRequest helloRequest(
            FlowCtrlProtocol::PROTOCOL_VERSION_CURRENT,
            FlowCtrlProtocol::PROTOCOL_VERSION_MIN,
            m_ClientDeviceID.c_str(), m_ReceiveBufSize, options);

        Broadcast(helloRequest.GetSendData(), helloRequest.GetSendSize(),
                  static_cast<uint8_t>(Channel::SERVICE));

        time_t startTime;
        time(&startTime);
        time_t curTime;
        time_t timeout = m_Timeout;
        m_Callback = callback;
        m_KeepLooking = ServerEnumCallback::DiscoveryCtrl::CONTINUE;

        while (true)
        {
            WaitForIncoming();

            if (m_KeepLooking != ServerEnumCallback::DiscoveryCtrl::CONTINUE)
            {
                res = m_LastResult;
                NLog::Debug(LOG_TAG,
                    "Instructed to stop looking for servers");
                break;
            }

            time(&curTime);
            if ((curTime - startTime) > timeout)
            {
                NLog::Debug(LOG_TAG,
                    "Stopped looking due to timeout");
                break;
            }
        }

        NLog::Debug(LOG_TAG, "Exited discovery loop");

        if ((*size = m_Servers.size()) == 0)
        {
            res = DatagramClientSessionFlowCtrl::Result::TIMEOUT;
        }

        m_Callback = nullptr;
        return res;
    }

    DatagramClientSessionFlowCtrl::Result
    ServerDiscoverySession::QueryServerInfo(
        ServerEnumCallback* callback, OptionsStorage options)
    {
        DatagramClientSessionFlowCtrl::Result res =
            DatagramClientSessionFlowCtrl::Result::OK;
        m_LastResult = DatagramClientSessionFlowCtrl::Result::OK;

        DiscoveryRequest helloRequest(
            FlowCtrlProtocol::PROTOCOL_VERSION_CURRENT,
            FlowCtrlProtocol::PROTOCOL_VERSION_MIN,
            m_ClientDeviceID.c_str(), m_ReceiveBufSize, options);

        Send(helloRequest.GetSendData(), helloRequest.GetSendSize(),
             static_cast<uint8_t>(Channel::SERVICE));

        m_Callback = callback;
        m_KeepLooking = ServerEnumCallback::DiscoveryCtrl::ABORT;

        WaitForIncoming();
        res = m_LastResult;

        NLog::Debug(LOG_TAG, "Queried server info");

        if (m_Servers.size() == 0)
        {
            res = DatagramClientSessionFlowCtrl::Result::TIMEOUT;
        }

        m_Callback = nullptr;
        return res;
    }

    void ServerDiscoverySession::WaitForIncoming()
    {
        // Blocking receive on the UDP socket with 1-second timeout
        if (m_Socket == nullptr)
            return;

        uint8_t recvBuf[65536];
        size_t bytesReceived = 0;

        // Set a short timeout for the receive so we can check the discovery timeout
        m_Socket->SetTimeout(1);

        ::nsdk::net::SocketResult result = m_Socket->Receive(recvBuf, sizeof(recvBuf), &bytesReceived);
        if (result == ::nsdk::net::SocketResult::OK && bytesReceived > 0)
        {
            // Get the sender address (use peer address as default)
            NSocketAddress receivedFrom = m_PeerAddress;

            // Process through flow control protocol
            OnDataReceived(recvBuf, bytesReceived, receivedFrom);
        }
    }

    DatagramClientSessionFlowCtrl::Result
    ServerDiscoverySession::OnInit()
    {
        return DatagramClientSessionFlowCtrl::Result::OK;
    }

    void ServerDiscoverySession::OnCompleteMessage(
        FlowCtrlProtocol::MessageID /*msgID*/,
        const void* buf, size_t size,
        const net::Socket::Address& receivedFrom, uint8_t optional)
    {
        uint8_t opCode = *(static_cast<const uint8_t*>(buf));

        if (optional == static_cast<uint8_t>(Channel::SERVICE))
        {
            if (opCode == static_cast<uint8_t>(SERVICE_OP_CODE::HELLO) ||
                opCode == static_cast<uint8_t>(SERVICE_OP_CODE::DISCOVERY))
            {
                HelloResponse resp;
                resp.ParseBuffer(buf, size);

                NLog::Debug(LOG_TAG, "Server accepting connections");

                uint8_t serverVersion =
                    static_cast<uint8_t>(resp.GetProtocolVersion());

                if (serverVersion >= FlowCtrlProtocol::PROTOCOL_VERSION_MIN)
                {
                    const std::vector<std::string>& transports =
                        resp.GetSupportedTransports();

                    for (auto it = transports.begin();
                         it != transports.end(); ++it)
                    {
                        ServerParameters::Ptr server =
                            std::make_shared<ServerParametersImpl>(
                                resp, *it, receivedFrom);
                        m_Servers.push_back(server);

                        if (m_Callback != nullptr)
                        {
                            m_KeepLooking =
                                m_Callback->OnServerDiscovered(server.get());
                            if (m_KeepLooking ==
                                ServerEnumCallback::DiscoveryCtrl::ABORT)
                            {
                                break;
                            }
                        }
                        m_LastResult =
                            DatagramClientSessionFlowCtrl::Result::OK;
                    }
                }
                else
                {
                    m_LastResult =
                        DatagramClientSessionFlowCtrl::Result::INVALID_VERSION;
                }
            }
            else if (opCode ==
                     static_cast<uint8_t>(SERVICE_OP_CODE::CONNECTION_REFUSED))
            {
                HelloRefused refused;
                refused.ParseBuffer(buf, size);

                NLog::Debug(LOG_TAG, "Server refusing connections");

                if (m_Callback != nullptr)
                {
                    m_KeepLooking = m_Callback->OnConnectionRefused();
                }
                m_LastResult =
                    DatagramClientSessionFlowCtrl::Result::REFUSED;
            }
        }
    }

    DatagramClientSessionFlowCtrl::Result
    ServerDiscoverySession::OnSessionTimeout()
    {
        NLog::Debug(LOG_TAG, "ServerDiscoverySession::OnSessionTimeout()");
        return DatagramClientSessionFlowCtrl::Result::OK;
    }

    ::nsdk::net::ClientSession::Result
    ServerDiscoverySession::OnSessionClose()
    {
        NLog::Debug(LOG_TAG, "ServerDiscoverySession::OnSessionClose()");
        return ::nsdk::net::ClientSession::Result::OK;
    }

    DatagramClientSessionFlowCtrl::Result
    ServerDiscoverySession::OnTerminate()
    {
        NLog::Debug(LOG_TAG, "ServerDiscoverySession::OnTerminate()");
        return DatagramClientSessionFlowCtrl::Result::OK;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // DiscoveryClient
    // ─────────────────────────────────────────────────────────────────────────

    DiscoveryClient::DiscoveryClient(
        const std::string& deviceID,
        ServerParametersImpl::Collection& servers,
        unsigned short port)
        : m_Servers(servers)
        , m_Port(port)
        , m_DeviceID(deviceID)
    {
        servers.clear();
    }

    ServerDiscoverySession::Ptr DiscoveryClient::Connect(const ::nsdk::net::Url& url)
    {
        // Create UDP socket, bind, and create discovery session directly.
        // This bypasses the base class Connect() which returns ClientSession::Ptr.
        auto socket = std::make_shared<::nsdk::net::UDPSocket>(::nsdk::net::AddressFamily::IPv4);
        socket->Open();
        socket->SetBroadcast(true);
        socket->SetReuseAddr(true);

        ::nsdk::net::IPv4Address peer(url.GetHost(), url.GetPort());

        auto session = std::make_shared<ServerDiscoverySession>(
            m_DeviceID, socket.get(), peer,
            FlowCtrlProtocol::UDP_MAX_MSS_SIZE_WITH_NO_FRAGMENTATION,
            m_Servers, m_Port);

        // Store socket to keep it alive
        m_ConnectSocket = socket;

        return session;
    }

    ::nsdk::net::ClientSession::Ptr DiscoveryClient::OnCreateSession(
        const ::nsdk::net::Address& peer,
        ::nsdk::net::Socket* connectSocket, void* /*params*/)
    {
        // This is called by the base class Connect() path.
        // For discovery, we use our custom Connect() above instead.
        // Return nullptr — discovery doesn't use this path.
        (void)peer;
        (void)connectSocket;
        return nullptr;
    }

} // namespace nsdk::transport_nimbus

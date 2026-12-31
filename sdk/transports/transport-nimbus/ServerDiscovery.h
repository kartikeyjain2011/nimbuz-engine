/*
 * NimbusStream SDK — Server Discovery
 *
 * AMD reference: sdk/transports/transport-amd/ServerDiscovery.h (136 lines)
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * AMD's ServerDiscovery.h defines:
 *   - ServerParametersImpl: concrete implementation of ServerParameters
 *     (stores server name, URL, version, datagram size, options from HelloResponse)
 *   - ServerDiscoverySession: client-side discovery session
 *     (sends discovery broadcast, collects server responses, enumerates servers)
 *   - DiscoveryClient: DatagramClient subclass that creates ServerDiscoverySessions
 *
 * NimbusStream changes:
 *   - NInterfaceImpl -> std::enable_shared_from_this
 *   - NSize -> NSize, NRect -> NRect, NRate -> NRate
 *   - NPropertyStoragePtr -> ClientImpl* (for options)
 *   - Same discovery protocol, same broadcast handling
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
#endif

#include "TransportClient.h"
#include "messages/service/Connect.h"
#include "DgramClientSessionFlowCtrl.h"

#include "net/Url.h"
#include "net/ClientSession.h"
#include "net/DatagramClient.h"

#include <vector>
#include <map>
#include <string>
#include <memory>

namespace nsdk::transport_nimbus
{
    // Forward declarations
    class ClientImpl;

    // =========================================================================
    // ServerParametersImpl — concrete implementation of ServerParameters
    //
    // AMD: nsdk::transport_amd::ServerParametersImpl
    //   inherits NInterfaceImpl<ServerParameters>
    //   Stores server info from HelloResponse: name, URL, version, datagram size,
    //   OS name, encryption flag, and typed option accessors.
    //
    // NimbusStream: uses std::shared_ptr instead of AMF ref-counting.
    // =========================================================================

    class ServerParametersImpl : public ServerParameters,
                                 public std::enable_shared_from_this<ServerParametersImpl>
    {
    public:
        typedef std::shared_ptr<ServerParametersImpl> Ptr;
        typedef std::vector<ServerParameters::Ptr> Collection;

        static const char* OPTION_MICROPHONE;
        static const char* OPTION_HORIZONTAL_FOV;
        static const char* OPTION_VERTICAL_FOV;
        static const char* OPTION_ENCODER_FRAME_SIZE_EYE;
        static const char* OPTION_KEYBOARD;
        static const char* OPTION_MOUSE;
        static const char* OPTION_TOUCHSCREEN;
        static const char* OPTION_PROFILE_PAYLOAD_SIZE;
        static const char* OPTION_ENCRYPTION;

    public:
        ServerParametersImpl(HelloResponse& serverDescriptor, const std::string& transport, const NSocketAddress& address);
        ServerParametersImpl(HelloResponse& serverDescriptor, const ::nsdk::net::Url& url);

        virtual const char* GetName() const override;
        virtual const char* GetUrl() const override;
        virtual int32_t     GetVersion() const override;
        virtual size_t      GetDatagramSize() const override;
        virtual bool        GetEncryption() const override;
        virtual const char* GetOsName() const override;

        virtual bool GetOptionBool(const char* name, bool& value) const override;
        virtual bool GetOptionUInt32(const char* name, uint32_t& value) const override;
        virtual bool GetOptionInt32(const char* name, int32_t& value) const override;
        virtual bool GetOptionInt64(const char* name, int64_t& value) const override;
        virtual bool GetOptionFloat(const char* name, float& value) const override;
        virtual bool GetOptionSize(const char* name, NSize& value) const override;
        virtual bool GetOptionRect(const char* name, NRect& value) const override;
        virtual bool GetOptionRate(const char* name, NRate& value) const override;
        virtual bool GetOptionString(const char* name, std::string& value) const override;

    private:
        // Options map — stores typed server options from HelloResponse.
        // AMD's HelloResponse had an inner Options type; we define it here
        // since our HelloResponse uses separate accessor methods instead.
        typedef std::map<std::string, std::string> Options;

        std::string                 m_Name;
        std::string                 m_Url;
        std::string                 m_OsName;
        int32_t                     m_Version = 0;
        size_t                      m_DatagramSize = 0;
        Options                     m_Options;
    };

    // =========================================================================
    // ServerDiscoverySession — client-side discovery session
    //
    // AMD: nsdk::transport_amd::ServerDiscoverySession
    //   inherits amf::AMFInterfaceBase + DatagramClientSessionFlowCtrl
    //   Sends discovery broadcast, collects HelloResponse from servers,
    //   populates ServerParametersImpl::Collection.
    //
    // NimbusStream: uses std::shared_ptr, same protocol logic.
    // =========================================================================

    class ServerDiscoverySession : public DatagramClientSessionFlowCtrl,
                                   public std::enable_shared_from_this<ServerDiscoverySession>
    {
    public:
        typedef std::shared_ptr<ServerDiscoverySession> Ptr;

    public:
        ServerDiscoverySession(const std::string& deviceID, ::nsdk::net::Socket* sock, const NSocketAddress& peer,
                               size_t receiveBufSize, ServerParametersImpl::Collection& servers, unsigned short port);

        Result EnumerateServers(ServerEnumCallback* callback, size_t* size, ClientImpl* options);
        Result QueryServerInfo(ServerEnumCallback* callback, ClientImpl* options);

    protected:
        virtual Result OnInit() override;
        virtual void OnCompleteMessage(FlowCtrlProtocol::MessageID msgID, const void* buf, size_t size,
                                       const NSocketAddress& receivedFrom, uint8_t optional) override;
        virtual Result OnSessionTimeout() override;
        virtual ::nsdk::net::ClientSession::Result OnSessionClose() override;
        virtual Result OnTerminate();

        /// Blocking receive — waits for incoming data on the socket with timeout.
        void WaitForIncoming();

    private:
        ServerParametersImpl::Collection&               m_Servers;
        ServerEnumCallback*                             m_Callback = nullptr;
        volatile ServerEnumCallback::DiscoveryCtrl      m_KeepLooking = ServerEnumCallback::DiscoveryCtrl::CONTINUE;
        volatile DatagramClientSessionFlowCtrl::Result  m_LastResult = DatagramClientSessionFlowCtrl::Result::OK;
        std::string                                     m_ClientDeviceID;
        size_t                                          m_ReceiveBufSize = 0;
    };

    // =========================================================================
    // DiscoveryClient — DatagramClient subclass for discovery
    //
    // AMD: nsdk::transport_amd::DiscoveryClient
    //   inherits net::DatagramClient
    //   Creates ServerDiscoverySession instances on Connect().
    //
    // NimbusStream: same pattern, std::shared_ptr.
    // =========================================================================

    class DiscoveryClient : public ::nsdk::net::DatagramClient
    {
    public:
        typedef std::shared_ptr<DiscoveryClient> Ptr;

    public:
        DiscoveryClient(const std::string& deviceID, ServerParametersImpl::Collection& servers, unsigned short port);

        /// Discovery-specific Connect that returns the correct session type.
        /// Bypasses base class Connect() which returns ClientSession::Ptr.
        ServerDiscoverySession::Ptr Connect(const ::nsdk::net::Url& url);

    protected:
        virtual ::nsdk::net::ClientSession::Ptr OnCreateSession(const ::nsdk::net::Address& peer,
                                                                 ::nsdk::net::Socket* connectSocket, void* params) override;

    private:
        DiscoveryClient(const DiscoveryClient&) = delete;
        DiscoveryClient& operator=(const DiscoveryClient&) = delete;

    private:
        ServerParametersImpl::Collection& m_Servers;
        unsigned short  m_Port;
        std::string     m_DeviceID;
    };

} // namespace nsdk::transport_nimbus

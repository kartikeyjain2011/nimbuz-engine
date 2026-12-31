/*
 * NimbusStream SDK — Discovery Session Implementation
 *
 * AMD reference: sdk/transports/transport-amd/DiscoverySessionImpl.h
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * AMD's DiscoverySessionImpl.h defines:
 *   - DiscoveryServerSessionImpl: server-side discovery session
 *     - Inherits UDPServerSessionImpl
 *     - Overrides OnCompleteMessage to handle DISCOVERY opcode
 *     - Responds with server info (name, capabilities, codec lists)
 *     - Tracks max received datagram size for negotiation
 *
 * NimbusStream changes:
 *   - nsdk::net::DatagramSocket → net::DatagramSocket (our net layer)
 *   - nsdk::net::Socket::Address → NSocketAddress
 *   - NInterfaceMultiImpl → std::make_shared
 *   - Same discovery protocol, same response format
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

#include "UDPServerSessionImpl.h"
#include "messages/service/Connect.h"

#include <memory>
#include <string>

namespace nsdk::transport_nimbus
{
    // =========================================================================
    // DiscoveryServerSessionImpl — server-side discovery session
    //
    // AMD: nsdk::transport_amd::DiscoveryServerSessionImpl
    //   inherits UDPServerSessionImpl
    //   Handles DISCOVERY broadcast requests from clients.
    //   Responds with HelloResponse containing server info.
    //   Validates protocol version and authorizes discovery.
    //
    // NimbusStream: same inheritance, std::shared_ptr.
    // =========================================================================

    class DiscoveryServerSessionImpl : public UDPServerSessionImpl
    {
    public:
        typedef std::shared_ptr<DiscoveryServerSessionImpl> Ptr;

        DiscoveryServerSessionImpl(ServerImpl* server, ::nsdk::net::DatagramSocket* sock,
                                   const NSocketAddress& peer, size_t sizeReceived);
        virtual ~DiscoveryServerSessionImpl();

        virtual void OnCompleteMessage(FlowCtrlProtocol::MessageID msgID, const void* buf, size_t size,
                                       const NSocketAddress& receivedFrom, uint8_t optional) override;

    private:
        DiscoveryServerSessionImpl(const DiscoveryServerSessionImpl&) = delete;
        DiscoveryServerSessionImpl& operator=(const DiscoveryServerSessionImpl&) = delete;

        void PopulateOptionsFromHello(const ConnectRequest& request);

    private:
        size_t      m_MaxSizeReceived = 0;
        std::string m_ClientDeviceID;
    };

} // namespace nsdk::transport_nimbus

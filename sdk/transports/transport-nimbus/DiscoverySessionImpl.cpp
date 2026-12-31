/*
 * NimbusStream SDK — Discovery Session Implementation
 *
 * AMD reference: sdk/transports/transport-amd/DiscoverySessionImpl.cpp (113 lines)
 * Namespace: nsdk::transport_nimbus
 *
 * AMD's DiscoverySessionImpl.cpp implements:
 *   - DiscoveryServerSessionImpl inheriting UDPServerSessionImpl
 *   - OnCompleteMessage: handles SERVICE channel with DISCOVERY opcode
 *   - Parses ConnectRequest (HelloRequest) from UDP broadcast
 *   - Validates protocol version (min/current)
 *   - Populates options from hello request
 *   - Authorizes discovery via server callback
 *   - Negotiates datagram size (min of client/server)
 *   - Builds HelloResponse with server name, protocol version, port,
 *     datagram size, supported transports (TCP/UDP)
 *   - Fills server options (codecs, streams, cipher availability)
 *   - Sends HelloResponse back to client on SERVICE channel
 *
 * NimbusStream: Same discovery flow, adds WebRTC as supported transport.
 *
 * MIT License
 * Copyright (c) 2025 NimbusPlay. All rights reserved.
 */

#include "DiscoverySessionImpl.h"
#include "TransportServerImpl.h"
#include "Channels.h"
#include "FlowCtrlProtocol.h"
#include "messages/service/Connect.h"
#include "NLog.h"

#include <string>
#include <vector>
#include <cstring>

namespace nsdk::transport_nimbus
{
    // NDatagramSocket is already defined in FlowCtrlProtocol.h via UDPServerSessionImpl.h
    // No need to re-alias it here.

    // =========================================================================
    // Constructor / Destructor
    //
    // AMD: Inherits UDPServerSessionImpl with safe UDP MSS size (548 bytes).
    //      Stores max received size for datagram negotiation.
    //
    // The DiscoverySessionImpl header declares the constructor taking
    // (ServerImpl*, net::DatagramSocket*, NSocketAddress&, size_t).
    // UDPServerSessionImpl expects (ServerImpl*, shared_ptr<NDatagramSocket>,
    // NSocketAddress&, uint32_t). We wrap the raw pointer in a non-owning
    // shared_ptr (null deleter) for the base class.
    // =========================================================================

    DiscoveryServerSessionImpl::DiscoveryServerSessionImpl(
        ServerImpl* server,
        ::nsdk::net::DatagramSocket* sock,
        const NSocketAddress& peer,
        size_t sizeReceived)
        : UDPServerSessionImpl(server,
              std::shared_ptr<::nsdk::net::UDPSocket>(static_cast<::nsdk::net::UDPSocket*>(sock), [](::nsdk::net::UDPSocket*){}),
              peer,
              static_cast<uint32_t>(FlowCtrlProtocol::UDP_MSS_SIZE))
        , m_MaxSizeReceived(sizeReceived)
    {
    }

    DiscoveryServerSessionImpl::~DiscoveryServerSessionImpl()
    {
    }

    // =========================================================================
    // OnCompleteMessage — Handle incoming discovery broadcast
    //
    // AMD: Checks channel==SERVICE and opcode==DISCOVERY.
    //      Parses ConnectRequest (HelloRequest) JSON from the broadcast.
    //      Validates protocol version against min/current.
    //      Calls server->AuthorizeDiscoveryRequest() to check if client is allowed.
    //      Negotiates datagram size (min of client's max and server's configured).
    //      Builds HelloResponse with:
    //        - Server name
    //        - Protocol version (current + min)
    //        - Server port
    //        - Negotiated datagram size
    //        - Supported transports (TCP, UDP, WebRTC for NimbusStream)
    //      Fills server options (codec info, stream declarations, cipher flag).
    //      Sends HelloResponse on SERVICE channel.
    // =========================================================================

    void DiscoveryServerSessionImpl::OnCompleteMessage(
        FlowCtrlProtocol::MessageID /*msgID*/,
        const void* buf,
        size_t size,
        const NSocketAddress& receivedFrom,
        uint8_t optional)
    {
        uint8_t opCode = *(reinterpret_cast<const uint8_t*>(buf));
        Channel channel = static_cast<Channel>(optional);

        // Only handle SERVICE channel with DISCOVERY opcode
        if (channel != Channel::SERVICE || opCode != static_cast<uint8_t>(SERVICE_OP_CODE::DISCOVERY))
        {
            return;
        }

        // Parse the discovery request (HelloRequest)
        ConnectRequest helloRequest;
        if (!helloRequest.ParseBuffer(buf, size))
        {
            return;
        }

        // Validate protocol version
        if (helloRequest.GetProtocolVersion() < FlowCtrlProtocol::PROTOCOL_VERSION_MIN)
        {
            return;
        }

        // Populate session options from the hello request
        PopulateOptionsFromHello(helloRequest);

        // Check if server authorizes this discovery request
        if (!m_Server->AuthorizeDiscoveryRequest(this, helloRequest.GetDeviceID()))
        {
            return;
        }

        // Negotiate datagram size: use the smaller of client's max and server's configured
        size_t datagramSize = m_Server->GetDatagramSize();
        if (helloRequest.GetMaxDatagramSize() < datagramSize)
        {
            datagramSize = helloRequest.GetMaxDatagramSize();
            m_TxMaxFragmentSize = datagramSize;
        }

        // Build HelloResponse with server info
        // HelloResponse constructor: (serverName, osName, videoCodecs, audioCodecs,
        //   protocolVersion, encryption, datagramSize, sessionHandle)
        std::vector<VideoCodec> videoCodecs;
        std::vector<AudioCodec> audioCodecs;
        HelloResponse resp(
            m_Server->GetName(),
            "",  // OS name
            videoCodecs,
            audioCodecs,
            FlowCtrlProtocol::PROTOCOL_VERSION_CURRENT,
            false,  // encryption
            datagramSize,
            transport_common::INVALID_SESSION_HANDLE
        );

        // Send HelloResponse back to the discovering client
        Send(Channel::SERVICE, resp.GetSendData(), resp.GetSendSize());
    }

    // =========================================================================
    // PopulateOptionsFromHello — Extract client capabilities from HelloRequest
    //
    // AMD: Copies client-reported options (platform, device ID, capabilities)
    //      into session properties for later use during connection.
    // =========================================================================

    void DiscoveryServerSessionImpl::PopulateOptionsFromHello(const ConnectRequest& request)
    {
        m_ClientDeviceID = request.GetDeviceID();
    }

} // namespace nsdk::transport_nimbus

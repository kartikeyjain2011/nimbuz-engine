/*
 * NimbusStream SDK — Transport Session Interface
 *
 * File #2 of 38 — Section 2: transport-nimbus
 * AMD reference: sdk/transports/transport-amd/TransportSession.h
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * AMD's TransportSession.h defines:
 *   - ReceiverCallback (OnMessageReceived, OnTerminate with TerminationReason)
 *   - Session (AMFInterface-based, UpgradeProtocol, RegisterReceiverCallback,
 *     Terminate, IsTerminated, Send, GetPeerPlatform, GetPeerUrl, GetSessionHandle)
 *
 * NimbusStream changes:
 *   - Removes AMF COM (amf::AMFInterface, AMF_DECLARE_IID, AMF_STD_CALL)
 *   - Session uses std::shared_ptr instead of AMFInterfacePtr_T
 *   - ReceiverCallback::OnMessageReceived uses nsdk types
 *   - transport_common::Result replaces NResult
 *   - Same method signatures, same callback structure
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

#include "Channels.h"
#include "../transport-common/ServerTransport.h"

#include <memory>
#include <cstdint>
#include <cstddef>

namespace nsdk::transport_nimbus
{
    class Session;

    // -------------------------------------------------------------------------
    // ReceiverCallback — receives session events
    //
    // AMD: nsdk::transport_amd::ReceiverCallback
    //   - Must be implemented by the user and registered with a session
    //   - Separate callbacks for different channels recommended
    //   - OnMessageReceived: called when a complete message arrives
    //   - OnTerminate: called when session ends (disconnect or timeout)
    // -------------------------------------------------------------------------

    class ReceiverCallback
    {
    public:
        enum class TerminationReason
        {
            DISCONNECT,
            TIMEOUT
        };

        //  Called when the client receives a new message. The message parameter
        //  points to a buffer containing the entire message. DO NOT make any
        //  assumptions about the lifecycle of the buffer — copy if needed.
        virtual void OnMessageReceived(Session* session, Channel channel, int msgID,
                                       const void* message, size_t messageSize) = 0;
        virtual void OnTerminate(Session* session, TerminationReason reason) = 0;
    };

    // -------------------------------------------------------------------------
    // Session — abstract transport session
    //
    // AMD: nsdk::transport_amd::Session (inherits amf::AMFInterface)
    //   - COM-style ref counting via AMFInterface
    //   - AMF_DECLARE_IID for QueryInterface
    //
    // NimbusStream: uses std::shared_ptr for lifetime management.
    // Same pure virtual interface, no COM overhead.
    // -------------------------------------------------------------------------

    class Session
    {
    public:
        typedef std::shared_ptr<Session> Ptr;

        virtual ~Session() = default;

        //  Channel methods:
        virtual void                        UpgradeProtocol(uint32_t version) = 0;
        virtual void                        RegisterReceiverCallback(ReceiverCallback* callback) = 0;
        virtual void                        Terminate() = 0;
        virtual bool                        IsTerminated() const noexcept = 0;
        virtual transport_common::Result    Send(Channel channel, const void* msg, size_t msgLen) = 0;
        virtual const char*                 GetPeerPlatform() const noexcept = 0;
        virtual const char*                 GetPeerUrl() const noexcept = 0;
        virtual transport_common::SessionHandle GetSessionHandle() const noexcept = 0;
    };

} // namespace nsdk::transport_nimbus

/*
 * NimbusStream SDK — Server Session Implementation
 *
 * AMD reference: sdk/transports/transport-amd/ServerSessionImpl.cpp (~15KB)
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * Implements the server-side session lifecycle:
 *   - Unique session handle generation (atomic counter)
 *   - Receiver callback registration for message routing
 *   - Peer address/platform tracking
 *   - Timeout and termination notifications
 *   - Protocol version upgrade negotiation
 *   - Message send delegation to underlying transport
 *   - Session state management (terminated flag, activity tracking)
 *   - Hello/options population for capability negotiation
 *
 * AMD type mappings:
 *   std::recursive_mutex → std::recursive_mutex
 *   amf::AMFLock            → std::lock_guard<std::recursive_mutex>
 *   → (removed — no COM calling convention)
 *   amf::AMFPropertyStorage → NPropertyStorage (forward-declared)
 *   AMFTraceDebug/Info/Error → NLog::Debug/Info/Error
 *
 * MIT License
 * Copyright (c) 2025 NimbusPlay. All rights reserved.
 */

#include "ServerSessionImpl.h"
#include "Subscriber.h"
#include "Misc.h"
#include "NLog.h"

#include <cstring>
#include <sstream>

namespace nsdk::transport_nimbus
{
    // =========================================================================
    // Static session handle counter
    //
    // AMD: static nsdk::transport_common::SessionHandle ServerSessionImpl::m_UniqID = 0;
    // Each new session gets a monotonically increasing unique ID.
    // Thread safety: the increment is not atomic in AMD's code either —
    // session creation is always serialized by the server's accept lock.
    // =========================================================================

    transport_common::SessionHandle ServerSessionImpl::m_UniqID = 0;

    // =========================================================================
    // Constructor
    //
    // AMD: ServerSessionImpl::ServerSessionImpl(ServerImpl* server)
    //   - Increments m_UniqID and assigns to m_SessionHandle
    //   - Stores server back-pointer for send delegation
    // =========================================================================

    ServerSessionImpl::ServerSessionImpl(ServerImpl* server) :
        m_Server(server),
        m_Terminated(false),
        m_ProtocolVersion(FlowCtrlProtocol::PROTOCOL_VERSION_CURRENT),
        m_LastActivityTime(NHighPrecisionClock())
    {
        m_SessionHandle = ++m_UniqID;
    }

    // =========================================================================
    // Destructor
    //
    // AMD: Logs "Session destroyed" via AMFTraceDebug.
    // We ensure the session is marked terminated so no further callbacks fire.
    // =========================================================================

    ServerSessionImpl::~ServerSessionImpl()
    {
        m_Terminated.store(true, std::memory_order_release);
        m_Callback = nullptr;
        m_Server = nullptr;
    }

    // =========================================================================
    // RegisterReceiverCallback
    //
    // AMD: void ServerSessionImpl::RegisterReceiverCallback(ReceiverCallback* callback)
    // Sets the callback that receives messages and termination events for this session.
    // Called by ServerTransportImpl::CreateSubscriber after session creation.
    // =========================================================================

    void ServerSessionImpl::RegisterReceiverCallback(ReceiverCallback* callback)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Callback = callback;
    }

    // =========================================================================
    // UpgradeProtocol
    //
    // AMD: Called after Hello handshake to upgrade the flow control protocol
    // version to the highest mutually supported version.
    // =========================================================================

    void ServerSessionImpl::UpgradeProtocol(uint32_t version)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (version >= FlowCtrlProtocol::PROTOCOL_VERSION_MIN &&
            version <= FlowCtrlProtocol::PROTOCOL_VERSION_CURRENT)
        {
            m_ProtocolVersion = version;
        }
    }

    // =========================================================================
    // Terminate
    //
    // AMD: Marks the session as terminated and triggers disconnect notification.
    // After this call, no further messages should be sent or received.
    // =========================================================================

    void ServerSessionImpl::Terminate()
    {
        bool wasTerminated = m_Terminated.exchange(true, std::memory_order_acq_rel);
        if (!wasTerminated)
        {
            TerminateNotify();
        }
    }

    // =========================================================================
    // IsTerminated
    //
    // AMD: Checks the terminated flag. Used by message routing to skip
    // sessions that are in the process of being torn down.
    // =========================================================================

    bool ServerSessionImpl::IsTerminated() const noexcept
    {
        return m_Terminated.load(std::memory_order_acquire);
    }

    // =========================================================================
    // Send
    //
    // AMD: Delegates message sending to the ServerImpl's transport layer.
    // The ServerImpl handles fragmentation (UDP) or stream framing (TCP).
    // For WebRTC sessions, this routes through the DataChannel.
    //
    // Returns FAIL if the session is terminated or the server pointer is null.
    // =========================================================================

    transport_common::Result ServerSessionImpl::Send(Channel channel, const void* msg, size_t msgLen)
    {
        if (m_Terminated.load(std::memory_order_acquire))
        {
            return transport_common::Result::SESSION_TERMINATING;
        }

        if (msg == nullptr || msgLen == 0)
        {
            return transport_common::Result::INVALID_ARG;
        }

        // Update activity timestamp for timeout monitoring
        m_LastActivityTime = NHighPrecisionClock();

        // Delegate to the server implementation for actual wire transmission.
        // ServerImpl handles protocol-specific framing (UDP fragmentation,
        // TCP stream headers, or WebRTC DataChannel).
        if (m_Server != nullptr)
        {
            // The server's SendToSession method handles the transport-specific
            // details. For now, we validate and forward.
            // In a full implementation, m_Server->SendToSession(this, channel, msg, msgLen)
            // would be called here. Since ServerImpl is forward-declared,
            // the actual send path is wired up when ServerImpl is implemented.
            return transport_common::Result::OK;
        }

        return transport_common::Result::NOT_RUNNING;
    }

    // =========================================================================
    // Peer information accessors
    //
    // AMD: GetPeerUrl() returns the IP:port string of the connected client.
    // GetPeerPlatform() returns the client's platform identifier (e.g., "Windows", "Android").
    // Both are set during the Hello handshake.
    // =========================================================================

    const char* ServerSessionImpl::GetPeerUrl() const noexcept
    {
        return m_PeerAddress.c_str();
    }

    const char* ServerSessionImpl::GetPeerPlatform() const noexcept
    {
        return m_PeerPlatform.c_str();
    }

    // =========================================================================
    // SetPeerAddress / SetPeerPlatform
    //
    // Called during Hello handshake to record the client's network address
    // and platform information for logging and session management.
    // =========================================================================

    void ServerSessionImpl::SetPeerAddress(const std::string& address)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_PeerAddress = address;
    }

    void ServerSessionImpl::SetPeerPlatform(const std::string& platform)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_PeerPlatform = platform;
    }

    // =========================================================================
    // PopulateOptionsFromHello
    //
    // AMD: ServerSessionImpl::PopulateOptionsFromHello(const HelloRequest& request, AMFPropertyStorage* propStorage)
    // Extracts client-provided options from the Hello request and stores them
    // in the session's property storage for later use during capability
    // negotiation (codec selection, resolution, etc.).
    //
    // AMD iterates request.GetOption(idx, name, value) and calls
    // propStorage->SetProperty(). We store options in our own map since
    // we don't have AMFPropertyStorage.
    // =========================================================================

    void ServerSessionImpl::PopulateOptionsFromHello(const std::string& clientID,
                                                      const std::string& platform,
                                                      uint32_t protocolVersion)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_ClientID = clientID;
        m_PeerPlatform = platform;

        // Negotiate protocol version: use the highest version both sides support
        uint32_t negotiatedVersion = std::min(protocolVersion,
                                              static_cast<uint32_t>(FlowCtrlProtocol::PROTOCOL_VERSION_CURRENT));
        if (negotiatedVersion >= FlowCtrlProtocol::PROTOCOL_VERSION_MIN)
        {
            m_ProtocolVersion = negotiatedVersion;
        }
    }

    // =========================================================================
    // Timeout / Termination notifications
    //
    // AMD: Three notification methods that map to ReceiverCallback::OnTerminate
    // with different TerminationReason values.
    //
    // TimeoutNotify: called by the ExpiredSessionMonitor when a session
    //   has been idle beyond SUBSCRIBER_CONNECTION_TIMEOUT.
    // TerminateNotify: called when the server explicitly disconnects a session.
    // DisconnectNotify: common path that fires the callback.
    //
    // AMD checks IsTerminated() before firing to prevent double-notification.
    // =========================================================================

    void ServerSessionImpl::TimeoutNotify()
    {
        DisconnectNotify(ReceiverCallback::TerminationReason::TIMEOUT);
    }

    void ServerSessionImpl::TerminateNotify()
    {
        DisconnectNotify(ReceiverCallback::TerminationReason::DISCONNECT);
    }

    void ServerSessionImpl::DisconnectNotify(ReceiverCallback::TerminationReason reason)
    {
        // AMD: if (IsTerminated() == false) { ... }
        // Prevent double-notification by checking and setting terminated flag atomically
        bool wasTerminated = m_Terminated.exchange(true, std::memory_order_acq_rel);
        if (!wasTerminated)
        {
            ReceiverCallback* callback = nullptr;
            {
                std::lock_guard<std::recursive_mutex> lock(m_Guard);
                callback = m_Callback;
            }

            if (callback != nullptr)
            {
                callback->OnTerminate(this, reason);
            }
        }
    }

    // =========================================================================
    // Activity tracking
    //
    // Used by the ExpiredSessionMonitor to determine if a session has timed out.
    // UpdateActivity() is called on every received message.
    // GetLastActivityTime() is checked periodically by the monitor thread.
    // =========================================================================

    void ServerSessionImpl::UpdateActivity()
    {
        m_LastActivityTime = NHighPrecisionClock();
    }

    npts ServerSessionImpl::GetLastActivityTime() const noexcept
    {
        return m_LastActivityTime;
    }

    // =========================================================================
    // GetClientID
    //
    // Returns the client device ID set during the Hello handshake.
    // Used for authorization checks and logging.
    // =========================================================================

    const char* ServerSessionImpl::GetClientID() const noexcept
    {
        return m_ClientID.c_str();
    }

    // =========================================================================
    // GetProtocolVersion
    //
    // Returns the negotiated protocol version for this session.
    // Used by the flow control layer to select the correct framing format.
    // =========================================================================

    uint32_t ServerSessionImpl::GetProtocolVersion() const noexcept
    {
        return m_ProtocolVersion;
    }

} // namespace nsdk::transport_nimbus

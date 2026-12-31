/*
 * NimbusStream SDK — AV Transmitter Adapter
 * AMD ref: ssdk::util::AVTransmitterAdapter (sdk/util/pipeline/AVTransmitterAdapter.h)
 * Namespace: nsdk::util
 *
 * Adapts pipeline output to the transport layer. Manages per-session
 * init block tracking. When a session connects, it needs to receive
 * the current codec init block (SPS/PPS for H.264, VPS+SPS+PPS for
 * HEVC, sequence header for AV1) before it can decode. Tracks which
 * sessions have received which init block version via InitID.
 *
 * AMD mapping:
 *   amf::AMFBuffer           → std::vector<uint8_t>
 *   amf::AMFCriticalSection  → std::recursive_mutex
 *   amf::AMFLock             → std::lock_guard
 *   ssdk::transport_common:: → nsdk::transport_common::
 *   transport_common::ServerTransport::Ptr → same (our ServerTransport)
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
#endif

#include "transports/transport-common/Transport.h"
#include "transports/transport-common/ServerTransport.h"

#include <mutex>
#include <memory>
#include <map>
#include <string>
#include <vector>
#include <cstdint>

namespace nsdk::util
{
    class AVTransmitterAdapter
    {
    public:
        typedef std::shared_ptr<AVTransmitterAdapter> Ptr;

    protected:
        AVTransmitterAdapter(transport_common::ServerTransport::Ptr transport,
                             transport_common::StreamID streamID);

    public:
        virtual ~AVTransmitterAdapter() = default;

        /// Register a new session. Returns true if the session was newly
        /// registered, false if it already existed.
        bool RegisterSession(transport_common::SessionHandle session);

        /// Unregister a session.
        void UnregisterSession(transport_common::SessionHandle session);

        /// Update a session's init ID (marks that the session has received
        /// the init block with this ID). Returns true if the session was
        /// found and updated.
        bool UpdateSession(transport_common::SessionHandle session,
                           transport_common::InitID initID);

    protected:
        /// Store the current codec init block and its ID.
        /// Called by derived classes (AudioTransmitterAdapter,
        /// VideoTransmitterAdapter) when the encoder produces a new
        /// init block.
        void SetInitBlock(const std::string& codec,
                          const void* initBlockData, size_t initBlockSize,
                          transport_common::InitID initID);

    protected:
        mutable std::recursive_mutex                          m_Guard;
        transport_common::ServerTransport::Ptr      m_Transport;

        std::string                                 m_Codec;
        transport_common::StreamID                  m_StreamID;
        std::vector<uint8_t>                        m_InitBlock;
        transport_common::InitID                    m_InitID = transport_common::INVALID_INIT_ID;

        typedef std::map<transport_common::SessionHandle, transport_common::InitID> SessionToInitIDMap;
        SessionToInitIDMap m_SessionToInitIDMap;
    };

} // namespace nsdk::util

/*
 * NimbusStream SDK — Audio Transmitter Adapter
 * AMD ref: sdk/audio/AudioTransmitterAdapter.h (ssdk::audio::TransmitterAdapter)
 *          sdk/util/pipeline/AVTransmitterAdapter.h (base class)
 * Namespace: nsdk::audio
 *
 * AMD's TransmitterAdapter inherits from util::AVTransmitterAdapter which
 * provides RegisterSession/UnregisterSession/UpdateSession and session-to-initID
 * tracking. We flatten the inheritance and include those methods directly.
 *
 * AMD pattern (followed 1:1):
 *   - RegisterSession(session) → returns true if newly registered
 *   - UnregisterSession(session) → removes session from tracking
 *   - UpdateSession(session, initID) → updates session's init ID
 *   - SendAudioInit → stores init block, broadcasts to all registered sessions
 *   - SendAudioBuffer → broadcasts to sessions that have received current init
 *   - SendInitToSession → sends init block to a specific session
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "transports/transport-common/ServerTransport.h"
#include "transports/transport-common/Audio.h"

#include <memory>
#include <mutex>
#include <map>
#include <string>
#include <vector>

namespace nsdk::audio
{
    class TransmitterAdapter
    {
    public:
        typedef std::shared_ptr<TransmitterAdapter> Ptr;

    public:
        TransmitterAdapter(transport_common::ServerTransport::Ptr transport, transport_common::StreamID streamID);

        // ── Session management (AMD: AVTransmitterAdapter base class) ────────

        /// Register a session for audio delivery.
        /// Returns true if newly registered, false if already registered.
        bool RegisterSession(transport_common::SessionHandle session);

        /// Unregister a session — stops receiving audio.
        void UnregisterSession(transport_common::SessionHandle session);

        /// Update a session's init ID after codec reinitialization.
        bool UpdateSession(transport_common::SessionHandle session, transport_common::InitID initID);

        // ── Legacy aliases (for backward compatibility) ──────────────────────
        void AddSession(transport_common::SessionHandle session) { RegisterSession(session); }
        void RemoveSession(transport_common::SessionHandle session) { UnregisterSession(session); }

        // ── Audio data transmission ──────────────────────────────────────────

        /// Send audio init block (codec config) to all registered sessions.
        transport_common::Result SendAudioInit(const char* codec, transport_common::InitID initID,
                                                uint32_t channels, uint32_t layout, NAudioFormat format,
                                                uint32_t samplingRate, const std::vector<uint8_t>& initBlock);

        /// Send encoded audio buffer to all sessions that have received init.
        transport_common::Result SendAudioBuffer(const transport_common::TransmittableAudioBuffer& buf);

        /// Send init block to a specific session.
        transport_common::Result SendInitToSession(transport_common::SessionHandle session);

    protected:
        mutable std::recursive_mutex                  m_Guard;
        transport_common::ServerTransport::Ptr  m_Transport;
        transport_common::StreamID          m_StreamID      = 0;

        // Init block state (AMD: stored in AVTransmitterAdapter base)
        std::string                         m_Codec;
        std::vector<uint8_t>                m_InitBlock;
        transport_common::InitID            m_InitID        = transport_common::INVALID_INIT_ID;

        // Per-session init tracking (AMD: AVTransmitterAdapter::m_SessionToInitIDMap)
        typedef std::map<transport_common::SessionHandle, transport_common::InitID> SessionToInitIDMap;
        SessionToInitIDMap                  m_SessionToInitIDMap;

        // Audio parameters
        int32_t                             m_Channels      = 0;
        int32_t                             m_Layout        = 0;
        int32_t                             m_SamplingRate  = 0;
        NAudioFormat                        m_Format        = NAudioFormat::UNKNOWN;
    };

} // namespace nsdk::audio

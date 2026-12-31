/*
 * NimbusStream SDK — Video Transmitter Adapter
 *
 * AMD ref: sdk/video/VideoTransmitterAdapter.h
 * AMD equivalent: ssdk::video::TransmitterAdapter
 * Namespace: nsdk::video
 *
 * Adapts encoded video frames from the NVENC encoder to the transport
 * layer (ServerTransport). Stores the last init block (SPS/PPS/VPS or
 * AV1 sequence header) so it can be re-sent to newly subscribing clients
 * without requiring the encoder to produce a new IDR.
 *
 * AMD pattern (followed 1:1):
 *   - Constructor takes (ServerTransport::Ptr, StreamID, QoS::Ptr)
 *   - QoS receives VideoOutputStats on every SendVideoFrame call
 *   - Per-session registration: RegisterSession / UnregisterSession / UpdateSession
 *   - SendVideoInit broadcasts to all registered sessions
 *   - SendVideoFrame broadcasts + feeds QoS
 *   - SendInitToSession sends init block to a specific session
 *
 * GPU: NVIDIA (NVENC output → transport)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "Defines.h"
#include "transports/transport-common/ServerTransport.h"
#include "util/QoS/QoS.h"

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>
#include <set>

namespace nsdk::video
{
    class VideoTransmitterAdapter
    {
    public:
        typedef std::shared_ptr<VideoTransmitterAdapter> Ptr;

        /// AMD pattern: TransmitterAdapter(transport, streamID, QoS)
        /// @param transport  Server transport for sending video data
        /// @param streamID   Stream identifier for multi-stream scenarios
        /// @param qos        QoS manager for encoder-side feedback (nullable)
        VideoTransmitterAdapter(transport_common::ServerTransport::Ptr transport,
                                transport_common::StreamID streamID,
                                util::QoS::Ptr qos);
        ~VideoTransmitterAdapter() = default;

        VideoTransmitterAdapter(const VideoTransmitterAdapter&) = delete;
        VideoTransmitterAdapter& operator=(const VideoTransmitterAdapter&) = delete;

        // ── Session management (AMD pattern) ─────────────────────────────────

        /// Register a session for video frame delivery.
        /// Returns true if newly registered, false if already registered.
        bool RegisterSession(transport_common::SessionHandle session);

        /// Unregister a session — stops receiving video frames.
        void UnregisterSession(transport_common::SessionHandle session);

        /// Update a session's init ID after codec reinitialization.
        void UpdateSession(transport_common::SessionHandle session, transport_common::InitID initID);

        // ── Video data transmission ──────────────────────────────────────────

        /// Send video init block (SPS/PPS/VPS or AV1 SeqHdr) to all registered sessions.
        /// Stores the init block for re-sending to late joiners.
        transport_common::Result SendVideoInit(
            const char* codec,
            transport_common::InitID initID,
            const NSize& resolution,
            const NRect& viewport,
            uint32_t bitDepth,
            bool stereoscopic,
            bool foveated,
            const void* initBlock,
            size_t initBlockSize);

        /// Send an encoded video frame to all registered sessions.
        /// AMD pattern: also passes VideoOutputStats to QoS for encoder feedback.
        transport_common::Result SendVideoFrame(
            const transport_common::TransmittableVideoFrame& frame,
            util::QoS::VideoOutputStats videoOutputStats);

        /// Re-send the stored init block to a specific session.
        /// Called when a new client subscribes mid-stream.
        transport_common::Result SendInitToSession(
            transport_common::SessionHandle session);

    private:
        transport_common::ServerTransport::Ptr  m_Transport;
        transport_common::StreamID              m_StreamID;
        util::QoS::Ptr                          m_QoS;

        // Registered sessions
        std::set<transport_common::SessionHandle> m_RegisteredSessions;

        // Per-session init tracking: session → last initID sent
        std::map<transport_common::SessionHandle, transport_common::InitID> m_SessionInitMap;

        // Cached init state for late-joining subscribers
        std::vector<uint8_t>                    m_LastInitBlock;
        std::string                             m_LastCodec;
        transport_common::InitID                m_LastInitID    = transport_common::INVALID_INIT_ID;
        NSize                                   m_Resolution    = {};
        NRect                                   m_Viewport      = {};
        uint32_t                                m_BitDepth      = 8;
        bool                                    m_Stereoscopic  = false;
        bool                                    m_Foveated      = false;

        mutable std::recursive_mutex            m_Guard; // AMD: AMFCriticalSection (recursive)
    };

} // namespace nsdk::video

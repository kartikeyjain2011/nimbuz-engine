/*
 * NimbusStream SDK — Transport Base Types
 *
 * File #001
 * AMD reference: sdk/transports/transport-common/Transport.h
 * Namespace: nsdk::transport_common (AMD: ssdk::transport_common)
 *
 * AMD's Transport.h includes:
 *   - CodecDescriptor.h, Video.h, Audio.h, Controller.h
 *   - amf/public/include/core/Variant.h
 *   - amf/public/include/core/PropertyStorageEx.h
 *   - Result enum (19 values)
 *   - Transport base class (protected ctor, virtual dtor)
 *   - StreamID (int64_t), InitID (int64_t), SessionHandle (int64_t)
 *   - DEFAULT_STREAM, INVALID_STREAM, INVALID_INIT_ID, INVALID_SESSION_HANDLE
 *
 * NimbusStream changes:
 *   - Replaces AMF includes with our own NimbusTypes.h
 *   - Adds WebRTC-specific Result codes
 *   - Same class structure, same typedefs, same constants
 *
 * GPU: NVIDIA (NvFBC + NVENC + NVDEC + CUDA)
 * Transport: WebRTC (libwebrtc) + WebSocket + QUIC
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

#include "CodecDescriptor.h"
#include "Video.h"
#include "Audio.h"
#include "Controller.h"

namespace nsdk::transport_common
{
    // -------------------------------------------------------------------------
    // Result — operation outcome codes
    //
    // AMD: ssdk::transport_common::Result (19 values)
    // We keep all 19 AMD values in the same order, then add WebRTC-specific
    // codes at the end so existing logic maps 1:1.
    // -------------------------------------------------------------------------

    enum class Result
    {
        OK = 0,
        FAIL,
        INVALID_ARG,
        PORT_BUSY,
        SESSION_TIMEOUT,
        SESSION_TERMINATING,
        SESSION_NOT_READY,
        NOT_WAITING_FOR_INCOMING,
        ALREADY_RUNNING,
        NOT_RUNNING,
        INVALID_MESSAGE,
        SERVERS_NOT_ENUMERATED,
        SERVER_NOT_AVAILABLE,
        CANT_SET_WHILE_RUNNING,
        CONNECTION_REFUSED,
        CONNECTION_TIMEOUT,
        CONNECTION_INVALID_VERSION,
        ALREADY_EXISTS,
        NOT_FOUND,
        NOT_SUPPORTED,              // Operation not supported by this transport

        // NimbusStream additions for WebRTC transport
        WEBRTC_OFFER_FAILED,
        WEBRTC_ANSWER_FAILED,
        WEBRTC_ICE_FAILED,
        DTLS_HANDSHAKE_FAILED,
        SRTP_SETUP_FAILED,
        SIGNALING_ERROR,
        DATACHANNEL_ERROR
    };

    // -------------------------------------------------------------------------
    // Transport — abstract base class
    //
    // AMD: ssdk::transport_common::Transport
    // Protected ctor prevents direct instantiation.
    // ServerTransport and ClientTransport inherit from this.
    // -------------------------------------------------------------------------

    class Transport
    {
    protected:
        Transport() = default;

    public:
        virtual ~Transport() = default;
    };

    // -------------------------------------------------------------------------
    // Core type aliases — identical to AMD
    //
    // AMD uses: typedef int64_t StreamID; etc.
    // We match exactly.
    // -------------------------------------------------------------------------

    typedef int64_t StreamID;
    constexpr const StreamID DEFAULT_STREAM = 0;
    constexpr const StreamID INVALID_STREAM = -1;

    typedef int64_t InitID;
    constexpr const InitID INVALID_INIT_ID = -1;

    typedef int64_t SessionHandle;
    constexpr const SessionHandle INVALID_SESSION_HANDLE = -1;

} // namespace nsdk::transport_common

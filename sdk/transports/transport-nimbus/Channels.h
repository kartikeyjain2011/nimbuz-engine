/*
 * NimbusStream SDK — Channel ID Constants
 *
 * File #1 of 38 — Section 2: transport-nimbus
 * AMD reference: sdk/transports/transport-amd/Channels.h
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * AMD's Channels.h defines:
 *   - Channel enum (SERVICE, VIDEO_OUT, AUDIO_OUT, AUDIO_IN, SENSORS_IN, etc.)
 *   - SERVICE_OP_CODE enum (DISCOVERY, CONNECTION_REFUSED, START, STOP, etc.)
 *   - SENSOR_OP_CODE enum (DEVICE_EVENT, TRACKABLE_DEVICE_CAPS, etc.)
 *   - VIDEO_OP_CODE enum (INIT, DATA, QOS, CURSOR, FORCE_UPDATE, etc.)
 *   - AUDIO_OP_CODE enum (INIT, DATA, INIT_REQUEST, INIT_ACK)
 *
 * NimbusStream changes:
 *   - Namespace: nsdk::transport_nimbus (was nsdk::transport_amd)
 *   - Same channel IDs and opcodes — wire protocol compatibility
 *   - Added WEBRTC_SIGNALING channel for SDP/ICE exchange
 *
 * MIT License
 * Copyright (c) 2025 NimbusPlay. All rights reserved.
 */

#pragma once

namespace nsdk::transport_nimbus
{
    enum class Channel
    {
        SERVICE,
        VIDEO_OUT,
        AUDIO_OUT,
        AUDIO_IN,
        SENSORS_IN,
        CONTROLLER_IN,      // deprecated
        MISC_OUT,
        SENSORS_OUT,
        USER_DEFINED,
        VIDEO_IN,
        CURSOR,              // Cursor bitmap + position updates
        APP,                 // Application-defined custom messages

        CHANNELS_COUNT,      //  Must always be the last after data channels

        WEBRTC_SIGNALING = 200,  // NimbusStream: SDP/ICE signaling channel
        SYSTEM = 255             // Transport-internal requests (e.g., missing fragment requests)
    };

    enum class SERVICE_OP_CODE
    {
        DISCOVERY,               // sent by client in broadcast during discovery
        CONNECTION_REFUSED,
        TRANSMISSION_FAILURE,    // deprecated
        START,
        STOP,
        TRACKABLE_DEVICE_CAPS,   // Client to Server
        UPDATE,
        HELLO,
        STAT_LATENCY,
        FORCE_IDR,               // deprecated — kept for backward compatibility
        PROFILING_DOWNSTREAM,    // deprecated
        PROFILING_UPSTREAM,      // deprecated
        PROFILING_ACK,           // deprecated
        PROFILING_NACK,          // deprecated
        TERMINATE_SESSION,
        SERVER_STAT,
        CODECS_UPDATE
    };

    enum class SENSOR_OP_CODE
    {
        // items 0 through 3 are reserved (not used in current protocol)
        DEVICE_EVENT = 4,
        TRACKABLE_DEVICE_CAPS,
        TRACKABLE_DEVICE_DISCONNECTED,
    };

    enum class VIDEO_OP_CODE
    {
        INIT,
        DATA,
        QOS,
        CURSOR,
        FORCE_UPDATE,    // replacement for FORCE_IDR in the correct channel
        INIT_REQUEST,
        INIT_ACK
    };

    enum class AUDIO_OP_CODE
    {
        INIT,
        DATA,
        INIT_REQUEST,    // request to send init data again
        INIT_ACK
    };

} // namespace nsdk::transport_nimbus

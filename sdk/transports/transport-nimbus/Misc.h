/*
 * NimbusStream SDK — Miscellaneous Constants
 * AMD ref: transport-amd/Misc.h (36 lines)
 * Namespace: nsdk::transport_nimbus
 *
 * Network constants: socket buffer sizes, default port.
 * AMD defines these as extern const — we match that pattern.
 * NimbusStream adds signaling/WebRTC port constants.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>

// Socket buffer sizes for UDP/TCP transport (5MB each, matching AMD)
extern const int SOCKET_BUF_SIZE_SND;
extern const int SOCKET_BUF_SIZE_RCV;

// Default port for legacy UDP/TCP transport (matches AMD: 1235)
extern const uint16_t DEFAULT_PORT;

// NimbusStream additions for WebRTC transport
extern const uint16_t DEFAULT_SIGNALING_PORT;
extern const uint16_t DEFAULT_WEBRTC_PORT;

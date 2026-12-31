/*
 * NimbusStream SDK — Miscellaneous Constants
 * AMD ref: transport-amd/Misc.cpp (31 lines)
 * Namespace: nsdk::transport_nimbus
 *
 * Network constants used throughout the transport layer.
 * AMD defines DEFAULT_PORT and socket buffer sizes here.
 * NimbusStream adds signaling/WebRTC ports for our dual transport.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "Misc.h"
#include "NLog.h"

const uint16_t DEFAULT_PORT = 1235;

const int SOCKET_BUF_SIZE_SND = (5 * 1024 * 1024);
const int SOCKET_BUF_SIZE_RCV = (5 * 1024 * 1024);

// NimbusStream additions for WebRTC/WebSocket transport
const uint16_t DEFAULT_SIGNALING_PORT = 8443;
const uint16_t DEFAULT_WEBRTC_PORT = 10000;

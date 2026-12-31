/*
 * NimbusStream SDK — Video Module Shared Definitions (Implementation)
 *
 * AMD reference: sdk/video/Defines.cpp
 * Namespace: nsdk::video
 *
 * Defines codec string constants and pipeline property key strings.
 * These are extern const definitions matching the declarations in Defines.h.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "Defines.h"

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // Codec string identifiers
    //
    // AMD: "avc", "hevc", "av1" — wire-protocol compatible.
    // These strings are used in VideoInit/AudioInit JSON messages and
    // in codec negotiation during the HELLO handshake.
    // ─────────────────────────────────────────────────────────────────────────

    const char* const CODEC_H264    = "avc";
    const char* const CODEC_HEVC    = "hevc";
    const char* const CODEC_AV1     = "av1";

    // ─────────────────────────────────────────────────────────────────────────
    // Pipeline property keys
    //
    // AMD uses wchar_t L"..." keys for AMF property storage.
    // NimbusStream uses narrow char const char* keys for NBuffer metadata.
    //
    // These are attached to NBuffer/NSurface objects as they flow through
    // the pipeline: capture → encode → transport → decode → present.
    // ─────────────────────────────────────────────────────────────────────────

    const char* const PROP_VIDEO_DISCONTINUITY  = "nsdk.video.discontinuity";
    const char* const PROP_ORIGIN_PTS           = "nsdk.video.originPts";
    const char* const PROP_STREAM_ID            = "nsdk.video.streamID";
    const char* const PROP_CLIENT_LATENCY_PTS   = "nsdk.video.clientLatencyPts";
    const char* const PROP_ENCODER_IN_PTS       = "nsdk.video.encoderInPts";
    const char* const PROP_ENCODER_LATENCY_PTS  = "nsdk.video.encoderLatencyPts";
    const char* const PROP_VIDEO_IN_PTS         = "nsdk.video.inTimestampPts";

} // namespace nsdk::video

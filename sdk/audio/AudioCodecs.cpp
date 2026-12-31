/*
 * NimbusStream SDK — Audio Codec Constants (Implementation)
 * AMD ref: sdk/audio/AudioCodecs.cpp (ssdk::audio)
 * Namespace: nsdk::audio
 *
 * Defines codec string identifiers and FFmpeg-compatible codec IDs.
 * AMD uses "AAC", "OPUS", "PCM-S16" as codec names and FFmpeg codec IDs
 * as string identifiers. We mirror the same pattern for wire compatibility.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "AudioCodecs.h"

namespace nsdk::audio
{
    const char* const CODEC_OPUS    = "OPUS";
    const char* const CODEC_AAC     = "AAC";
    const char* const CODEC_PCM     = "PCM-S16";

    const char* const CODEC_ID_OPUS = "86076";
    const char* const CODEC_ID_AAC  = "86018";
    const char* const CODEC_ID_PCM  = "3000";

} // namespace nsdk::audio

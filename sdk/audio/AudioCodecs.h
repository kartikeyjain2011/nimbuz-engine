/*
 * NimbusStream SDK — Audio Codec Constants
 * AMD ref: sdk/audio/AudioCodecs.h (ssdk::audio)
 * Namespace: nsdk::audio
 *
 * Codec string identifiers, FFmpeg-compatible codec IDs, and audio
 * configuration constants used across the entire audio subsystem.
 *
 * AMD defines CODEC_AAC, CODEC_OPUS, CODEC_PCM as string names,
 * CODEC_ID_* as FFmpeg codec ID strings, and CODEC_*_FFMPEG_ID as
 * integer constants. We mirror all of these for wire compatibility.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>

namespace nsdk::audio
{
    // -------------------------------------------------------------------------
    // Result codes for audio engine operations (encode + decode)
    //
    // Shared by AudioEncodeEngine and AudioDecodeEngine.
    // Matches AMD's AMF_RESULT subset used in the audio subsystem.
    // -------------------------------------------------------------------------
    enum class Result : int32_t
    {
        OK              = 0,
        FAIL            = -1,
        NOT_INITIALIZED = -2,
        INVALID_ARG     = -3,
        INPUT_FULL      = -4,
        NEED_MORE_INPUT = -5,
        NOT_SUPPORTED   = -6,
        EOF_REACHED     = -7
    };

    // -------------------------------------------------------------------------
    // Codec string identifiers (wire-protocol compatible with AMD ssdk::audio)
    // -------------------------------------------------------------------------
    extern const char* const CODEC_OPUS;        // "OPUS"
    extern const char* const CODEC_AAC;         // "AAC"
    extern const char* const CODEC_PCM;         // "PCM-S16"

    // Codec ID strings (FFmpeg codec IDs as strings, matching AMD)
    extern const char* const CODEC_ID_OPUS;     // "86076"
    extern const char* const CODEC_ID_AAC;      // "86018"
    extern const char* const CODEC_ID_PCM;      // "3000"

    // FFmpeg codec ID integers (matching AMD ssdk::audio constants)
    constexpr int CODEC_AAC_FFMPEG_ID   = 86018;
    constexpr int CODEC_OPUS_FFMPEG_ID  = 86076;
    constexpr int CODEC_PCM_FFMPEG_ID   = 3000;

    // Property key for discontinuity flag on audio buffers
    // AMD: L"ssdk::audio::AUDIO_DISCONTINUITY" — bool property on first buffer after PTS break
    constexpr const char* AUDIO_DISCONTINUITY = "nsdk::audio::AUDIO_DISCONTINUITY";

    // -------------------------------------------------------------------------
    // Default audio parameters for cloud gaming
    // -------------------------------------------------------------------------
    static constexpr uint32_t DEFAULT_SAMPLE_RATE   = 48000;
    static constexpr uint32_t DEFAULT_CHANNELS      = 2;        // Stereo
    static constexpr uint32_t DEFAULT_FRAME_SIZE_MS = 20;       // 20ms Opus frame
    static constexpr uint32_t DEFAULT_BITRATE       = 128000;   // 128 kbps

    // Opus-specific constants
    static constexpr uint32_t OPUS_FRAME_SAMPLES    = DEFAULT_SAMPLE_RATE * DEFAULT_FRAME_SIZE_MS / 1000; // 960
    static constexpr uint32_t OPUS_MAX_PACKET_SIZE  = 4000;

    // -------------------------------------------------------------------------
    // SampleFormat — replaces amf::AMF_AUDIO_FORMAT for encoder/decoder config
    //
    // Note: NAudioFormat in transport-common/Audio.h covers the full set
    // including planar formats. This enum is for encoder/decoder config only.
    // -------------------------------------------------------------------------
    enum class SampleFormat : int32_t
    {
        UNKNOWN     = -1,
        S16         = 0,    // Signed 16-bit integer
        S32         = 1,    // Signed 32-bit integer
        F32         = 2,    // 32-bit float
        F64         = 3,    // 64-bit float
        U8          = 4     // Unsigned 8-bit
    };

    // -------------------------------------------------------------------------
    // AudioEncoderConfig — configuration for audio encoders
    // -------------------------------------------------------------------------
    struct AudioEncoderConfig
    {
        const char* codec       = "opus";
        uint32_t    sampleRate  = DEFAULT_SAMPLE_RATE;
        uint32_t    channels    = DEFAULT_CHANNELS;
        uint32_t    bitrate     = DEFAULT_BITRATE;
        uint32_t    frameSizeMs = DEFAULT_FRAME_SIZE_MS;
        SampleFormat format     = SampleFormat::F32;
        bool        enableFEC   = true;     // Forward Error Correction (Opus)
        bool        enableDTX   = false;    // Discontinuous Transmission
        bool        cbr         = true;     // Constant bitrate for streaming
        int32_t     complexity  = 10;       // Opus complexity (0-10)
    };

    // -------------------------------------------------------------------------
    // AudioDecoderConfig — configuration for audio decoders
    // -------------------------------------------------------------------------
    struct AudioDecoderConfig
    {
        const char* codec       = "opus";
        uint32_t    sampleRate  = DEFAULT_SAMPLE_RATE;
        uint32_t    channels    = DEFAULT_CHANNELS;
        SampleFormat format     = SampleFormat::F32;
    };

} // namespace nsdk::audio

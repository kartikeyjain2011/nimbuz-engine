/*
 * NimbusStream SDK — VSR Upscale Types
 *
 * SDK-native configuration + enums for NVIDIA VSR NIM AI upscaling, mapped 1:1
 * to the documented nvidia.video_processing.v1beta1 gRPC enums. Keeping these
 * SDK-native means the rest of the pipeline never depends directly on the
 * generated gRPC stubs — only VsrNimClient.cpp does.
 *
 * Values mirror the VSR NIM Configuration doc
 * (docs.nvidia.com/nim/maxine/vsr/1.0.10 → streaming/configuration).
 *
 * Namespace: nsdk::video::upscale
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>
#include <string>

namespace nsdk::video::upscale
{
    // Mirrors nvidia.video_processing.v1beta1.StreamType.
    enum class VsrStreamType
    {
        GRPC,   // media buffers over the gRPC stream
        UDP,    // media over RTP/UDP, control over gRPC
        FILE    // presigned object-store URLs
    };

    // Mirrors nvidia.video_processing.v1beta1.VideoCodec.
    enum class VsrCodec
    {
        H264,
        HEVC,
        AV1
    };

    // Mirrors nvidia.video_processing.v1beta1.VideoQuality.
    enum class VsrQuality
    {
        HIGH,        // VIDEO_QUALITY_HIGH (default)
        MEDIUM,      // VIDEO_QUALITY_MEDIUM
        LOW_LATENCY, // VIDEO_QUALITY_LOW_LATENCY
        LOSSLESS     // VIDEO_QUALITY_LOSSLESS
    };

    // ─────────────────────────────────────────────────────────────────────────
    // VsrUpscaleConfig — one VSR session's configuration.
    //
    // Documented constraints (Configuration → Resolution Limits):
    //   input width  192..4096, input height 128..4096
    //   max scale ratio 4x per dimension
    //   H.264 output ≤ 4096x4096; HEVC/AV1 output ≤ 8192x8192
    // For best results, input resolution should be LOWER than target (e.g. 720p
    // input → 1440p/4K output).
    // ─────────────────────────────────────────────────────────────────────────
    struct VsrUpscaleConfig
    {
        // Endpoint of the VSR NIM gRPC service (default container port 8001).
        std::string endpoint          = "127.0.0.1:8001";

        // Transport for input and output media.
        VsrStreamType inputStreamType  = VsrStreamType::GRPC;
        VsrStreamType outputStreamType = VsrStreamType::GRPC;

        // Codec of the compressed input (and output; defaults to input codec).
        VsrCodec      codec            = VsrCodec::H264;

        // Required: non-zero target output resolution.
        uint32_t      targetWidth      = 2560;
        uint32_t      targetHeight     = 1440;

        // Quality preset (defaults to HIGH at the service if unspecified).
        VsrQuality    quality          = VsrQuality::HIGH;

        // For STREAM_TYPE_FILE only: presigned input/output URLs.
        std::string   inputPresignedUrl;
        std::string   outputPresignedUrl;

        // For STREAM_TYPE_UDP only: RTP endpoints (address:port).
        std::string   inputRtpEndpoint;
        std::string   outputRtpEndpoint;

        // Connection deadline for the initial handshake (ms).
        int           connectTimeoutMs = 10000;

        // Validate against the documented resolution limits. Returns false and
        // fills `err` when the config would be rejected by the service.
        bool Validate(std::string& err) const
        {
            if (targetWidth == 0 || targetHeight == 0)
            {
                err = "target_resolution width/height must be non-zero";
                return false;
            }
            const uint32_t maxOut = (codec == VsrCodec::H264) ? 4096u : 8192u;
            if (targetWidth > maxOut || targetHeight > maxOut)
            {
                err = "target resolution exceeds codec output limit (" +
                      std::to_string(maxOut) + ")";
                return false;
            }
            return true;
        }
    };

    // ── Enum → documented proto enum-name helpers (for logging / JSON) ──────
    inline const char* ToProtoName(VsrStreamType t)
    {
        switch (t)
        {
            case VsrStreamType::GRPC: return "STREAM_TYPE_GRPC";
            case VsrStreamType::UDP:  return "STREAM_TYPE_UDP";
            case VsrStreamType::FILE: return "STREAM_TYPE_FILE";
        }
        return "STREAM_TYPE_UNSPECIFIED";
    }

    inline const char* ToProtoName(VsrCodec c)
    {
        switch (c)
        {
            case VsrCodec::H264: return "VIDEO_CODEC_H264";
            case VsrCodec::HEVC: return "VIDEO_CODEC_HEVC";
            case VsrCodec::AV1:  return "VIDEO_CODEC_AV1";
        }
        return "VIDEO_CODEC_UNSPECIFIED";
    }

    inline const char* ToProtoName(VsrQuality q)
    {
        switch (q)
        {
            case VsrQuality::HIGH:        return "VIDEO_QUALITY_HIGH";
            case VsrQuality::MEDIUM:      return "VIDEO_QUALITY_MEDIUM";
            case VsrQuality::LOW_LATENCY: return "VIDEO_QUALITY_LOW_LATENCY";
            case VsrQuality::LOSSLESS:    return "VIDEO_QUALITY_LOSSLESS";
        }
        return "VIDEO_QUALITY_UNSPECIFIED";
    }

} // namespace nsdk::video::upscale

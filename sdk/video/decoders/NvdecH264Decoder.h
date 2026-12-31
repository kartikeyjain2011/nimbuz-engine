/*
 * NimbusStream SDK — NVDEC H.264 (AVC) Decoder
 * AMD ref: sdk/video/decoders/ (H.264 HW decode)
 * Namespace: nsdk::video
 *
 * Concrete NVDEC decoder for H.264/AVC bitstreams.
 * Uses cudaVideoCodec_H264 with the CUVID parser.
 * HDR is not supported for H.264 (8-bit only in practice).
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "NvdecDecoder.h"

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // NvdecH264Decoder — H.264/AVC hardware decode via NVDEC
    //
    // Supports Baseline, Main, High profiles.
    // Typical use: client-side decode of cloud gaming H.264 streams.
    //
    // H.264 does not carry HDR metadata (no Main10 profile on NVDEC for H.264
    // in practice), so IsHDRSupported() returns false.
    // ─────────────────────────────────────────────────────────────────────────

    class NvdecH264Decoder : public NvdecDecoder
    {
    public:
        typedef std::shared_ptr<NvdecH264Decoder> Ptr;

        explicit NvdecH264Decoder(CUcontext cudaCtx);
        ~NvdecH264Decoder() override;

        // ── Codec-specific overrides ─────────────────────────────────────────

        const char* GetCodecName() const noexcept override;
        cudaVideoCodec GetCuvidCodecType() const noexcept override;
        bool IsHDRSupported() const noexcept override;
    };

} // namespace nsdk::video

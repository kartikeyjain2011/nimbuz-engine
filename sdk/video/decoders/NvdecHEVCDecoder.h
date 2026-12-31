/*
 * NimbusStream SDK — NVDEC HEVC (H.265) Decoder
 * AMD ref: sdk/video/decoders/ (HEVC HW decode)
 * Namespace: nsdk::video
 *
 * Concrete NVDEC decoder for HEVC/H.265 bitstreams.
 * Uses cudaVideoCodec_HEVC with the CUVID parser.
 * Supports HDR via HEVC Main10 profile (10-bit decode, Pascal+).
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "NvdecDecoder.h"

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // NvdecHEVCDecoder — HEVC/H.265 hardware decode via NVDEC
    //
    // Supports Main and Main10 profiles.
    // Main10 enables 10-bit HDR decode (Pascal and newer GPUs).
    //
    // Typical use: client-side decode of cloud gaming HEVC streams,
    // including HDR10 content with ST.2086 mastering display metadata.
    // ─────────────────────────────────────────────────────────────────────────

    class NvdecHEVCDecoder : public NvdecDecoder
    {
    public:
        typedef std::shared_ptr<NvdecHEVCDecoder> Ptr;

        explicit NvdecHEVCDecoder(CUcontext cudaCtx);
        ~NvdecHEVCDecoder() override;

        // ── Codec-specific overrides ─────────────────────────────────────────

        const char* GetCodecName() const noexcept override;
        cudaVideoCodec GetCuvidCodecType() const noexcept override;
        bool IsHDRSupported() const noexcept override;
    };

} // namespace nsdk::video

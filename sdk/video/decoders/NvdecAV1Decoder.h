/*
 * NimbusStream SDK — NVDEC AV1 Decoder
 * AMD ref: sdk/video/decoders/ (AV1 HW decode)
 * Namespace: nsdk::video
 *
 * Concrete NVDEC decoder for AV1 bitstreams.
 * Uses cudaVideoCodec_AV1 with the CUVID parser.
 * Supports HDR via AV1 Main profile 10-bit (Ada Lovelace+).
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "NvdecDecoder.h"

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // NvdecAV1Decoder — AV1 hardware decode via NVDEC
    //
    // AV1 Main profile supports both 8-bit and 10-bit decode.
    // 10-bit enables HDR content (Ada Lovelace and newer GPUs).
    //
    // Typical use: client-side decode of next-gen cloud gaming AV1 streams,
    // offering better compression efficiency than HEVC at equivalent quality.
    // ─────────────────────────────────────────────────────────────────────────

    class NvdecAV1Decoder : public NvdecDecoder
    {
    public:
        typedef std::shared_ptr<NvdecAV1Decoder> Ptr;

        explicit NvdecAV1Decoder(CUcontext cudaCtx);
        ~NvdecAV1Decoder() override;

        // ── Codec-specific overrides ─────────────────────────────────────────

        const char* GetCodecName() const noexcept override;
        cudaVideoCodec GetCuvidCodecType() const noexcept override;
        bool IsHDRSupported() const noexcept override;
    };

} // namespace nsdk::video

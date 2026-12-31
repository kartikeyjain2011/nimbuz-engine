/*
 * NimbusStream SDK — Generic NVDEC Decoder Base
 * AMD ref: sdk/video/decoders/ (common decode helpers)
 * Namespace: nsdk::video
 *
 * Extends VideoDecodeEngine with common NVDEC decode helpers shared
 * by all concrete codec decoders (H.264, HEVC, AV1).
 *
 * Provides:
 *   - GetDecodedSurfaceFormat(): selects NV12 vs P016 based on bit depth
 *
 * With NvDecoder integration, the surface format selection and decoder
 * creation are handled by NvDecoder internally. This layer remains for
 * API compatibility and any future shared decode helpers.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "VideoDecodeEngine.h"

#include <cuda.h>
#include <cuviddec.h>

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // NvdecDecoder — generic NVDEC base with common decode helpers
    //
    // Sits between VideoDecodeEngine (abstract) and the concrete codec
    // decoders (NvdecH264Decoder, NvdecHEVCDecoder, NvdecAV1Decoder).
    // ─────────────────────────────────────────────────────────────────────────

    class NvdecDecoder : public VideoDecodeEngine
    {
    public:
        typedef std::shared_ptr<NvdecDecoder> Ptr;

    protected:
        explicit NvdecDecoder(CUcontext cudaCtx);

    public:
        ~NvdecDecoder() override;

        // ── Common decode helpers ────────────────────────────────────────────

        /// Select the decoded surface format based on bit depth.
        /// 8-bit → cudaVideoSurfaceFormat_NV12
        /// 10-bit or higher → cudaVideoSurfaceFormat_P016
        cudaVideoSurfaceFormat GetDecodedSurfaceFormat() const noexcept;

        /// Overload accepting explicit bit depth.
        static cudaVideoSurfaceFormat GetDecodedSurfaceFormat(uint32_t bitDepth) noexcept;
    };

} // namespace nsdk::video

/*
 * NimbusStream SDK — NVDEC HEVC (H.265) Decoder (Implementation)
 * AMD ref: sdk/video/decoders/ (HEVC HW decode)
 * Namespace: nsdk::video
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "NvdecHEVCDecoder.h"

namespace nsdk::video
{
    NvdecHEVCDecoder::NvdecHEVCDecoder(CUcontext cudaCtx)
        : NvdecDecoder(cudaCtx)
    {
    }

    NvdecHEVCDecoder::~NvdecHEVCDecoder() = default;

    const char* NvdecHEVCDecoder::GetCodecName() const noexcept
    {
        return "hevc";
    }

    cudaVideoCodec NvdecHEVCDecoder::GetCuvidCodecType() const noexcept
    {
        return cudaVideoCodec_HEVC;
    }

    bool NvdecHEVCDecoder::IsHDRSupported() const noexcept
    {
        return true;
    }

} // namespace nsdk::video

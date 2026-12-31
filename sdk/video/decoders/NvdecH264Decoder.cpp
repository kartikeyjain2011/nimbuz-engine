/*
 * NimbusStream SDK — NVDEC H.264 (AVC) Decoder (Implementation)
 * AMD ref: sdk/video/decoders/ (H.264 HW decode)
 * Namespace: nsdk::video
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "NvdecH264Decoder.h"

namespace nsdk::video
{
    NvdecH264Decoder::NvdecH264Decoder(CUcontext cudaCtx)
        : NvdecDecoder(cudaCtx)
    {
    }

    NvdecH264Decoder::~NvdecH264Decoder() = default;

    const char* NvdecH264Decoder::GetCodecName() const noexcept
    {
        return "avc";
    }

    cudaVideoCodec NvdecH264Decoder::GetCuvidCodecType() const noexcept
    {
        return cudaVideoCodec_H264;
    }

    bool NvdecH264Decoder::IsHDRSupported() const noexcept
    {
        return false;
    }

} // namespace nsdk::video

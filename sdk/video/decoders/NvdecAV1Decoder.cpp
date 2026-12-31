/*
 * NimbusStream SDK — NVDEC AV1 Decoder (Implementation)
 * AMD ref: sdk/video/decoders/ (AV1 HW decode)
 * Namespace: nsdk::video
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "NvdecAV1Decoder.h"

namespace nsdk::video
{
    NvdecAV1Decoder::NvdecAV1Decoder(CUcontext cudaCtx)
        : NvdecDecoder(cudaCtx)
    {
    }

    NvdecAV1Decoder::~NvdecAV1Decoder() = default;

    const char* NvdecAV1Decoder::GetCodecName() const noexcept
    {
        return "av1";
    }

    cudaVideoCodec NvdecAV1Decoder::GetCuvidCodecType() const noexcept
    {
        return cudaVideoCodec_AV1;
    }

    bool NvdecAV1Decoder::IsHDRSupported() const noexcept
    {
        return true;
    }

} // namespace nsdk::video

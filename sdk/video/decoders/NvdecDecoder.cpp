/*
 * NimbusStream SDK — Generic NVDEC Decoder Base (Implementation)
 * AMD ref: sdk/video/decoders/ (common decode helpers)
 * Namespace: nsdk::video
 *
 * Surface format selection shared by all concrete NVDEC codec decoders.
 * Decoder creation is now handled by NvDecoder helper internally.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "NvdecDecoder.h"

namespace nsdk::video
{
    NvdecDecoder::NvdecDecoder(CUcontext cudaCtx)
        : VideoDecodeEngine(cudaCtx)
    {
    }

    NvdecDecoder::~NvdecDecoder() = default;

    cudaVideoSurfaceFormat NvdecDecoder::GetDecodedSurfaceFormat() const noexcept
    {
        return GetDecodedSurfaceFormat(m_Config.bitDepth);
    }

    cudaVideoSurfaceFormat NvdecDecoder::GetDecodedSurfaceFormat(uint32_t bitDepth) noexcept
    {
        if (bitDepth > 8)
        {
            return cudaVideoSurfaceFormat_P016;
        }
        return cudaVideoSurfaceFormat_NV12;
    }

} // namespace nsdk::video

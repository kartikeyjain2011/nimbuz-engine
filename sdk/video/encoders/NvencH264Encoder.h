/*
 * NimbusStream SDK — NVENC H.264 Encoder
 *
 * AMD reference: sdk/video/encoders/GPUEncoderH264.h
 * Namespace: nsdk::video (AMD: ssdk::video)
 *
 * Concrete H.264 encoder using NVIDIA NVENC.
 * Supports Baseline, Main, and High profiles.
 * H.264 does not support HDR on most GPUs (8-bit only).
 *
 * AMD → NimbusStream mapping:
 *   GPUEncoderH264          → NvencH264Encoder
 *   AMFComponent            → NVENC C API (NV_ENCODE_API_FUNCTION_LIST)
 *   AMFVideoEncoderVCE_AVC  → NV_ENC_CODEC_H264_GUID
 *   AMF_VIDEO_ENCODER_*     → NV_ENC_CONFIG_H264 fields
 *
 * GPU: NVIDIA (NVENC via nvEncodeAPI.h)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "VideoEncodeEngine.h"

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // NvencH264Encoder — H.264 (AVC) encoder via NVENC
    //
    // AMD equivalent: ssdk::video::GPUEncoderH264
    //   - AMD wraps AMFVideoEncoderVCE_AVC component
    //   - We configure NV_ENC_CODEC_H264_GUID with NV_ENC_CONFIG_H264
    //
    // Cloud gaming settings:
    //   - Profile: Main (default) or High for better compression
    //   - Standard IDR-based GOP (gopLength=120) for decoder bootstrap
    //   - IDR period = gopLength (periodic IDR every 2s at 60fps)
    //   - Slice mode for parallel decode on client
    // ─────────────────────────────────────────────────────────────────────────

    class NvencH264Encoder : public VideoEncodeEngine
    {
    public:
        explicit NvencH264Encoder(CUcontext cudaCtx);
        ~NvencH264Encoder() override = default;

        // ── Pure virtual implementations ─────────────────────────────────────

        /// Returns "avc" (CODEC_H264).
        const char* GetCodecName() const noexcept override;

        /// Configure H.264-specific NVENC parameters.
        /// Sets NV_ENC_CODEC_H264_GUID, profile GUID, H264 config struct.
        bool ConfigureCodecParams(NV_ENC_INITIALIZE_PARAMS& initParams) override;

        /// Map NV_ENC_PIC_TYPE from lock bitstream to SubframeType.
        /// IDR, I, P, B mapping for H.264 NAL unit types.
        bool DetermineFrameType(
            const NV_ENC_LOCK_BITSTREAM& lockParams,
            transport_common::VideoFrame::SubframeType& type) const override;

        /// H.264 does not support HDR on most GPUs (8-bit only).
        bool IsHDRSupported() const noexcept override;

        /// Returns false — H.264 has no HDR capability.
        bool EnableHDR(bool enable) override;

        /// Retrieve SPS/PPS via NvEncGetSequenceParams.
        bool GetExtraData(std::vector<uint8_t>& extraData) override;

    private:
        NvencH264Encoder(const NvencH264Encoder&) = delete;
        NvencH264Encoder& operator=(const NvencH264Encoder&) = delete;

        /// Map H264Profile enum to NV_ENC_H264_PROFILE_*_GUID.
        static GUID ToNvEncH264ProfileGUID(H264Profile profile);

        /// H.264-specific codec config (embedded in m_EncodeConfig).
        NV_ENC_CONFIG_H264  m_H264Config = {};
    };

} // namespace nsdk::video

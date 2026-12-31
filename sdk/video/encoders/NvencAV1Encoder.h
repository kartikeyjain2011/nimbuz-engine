/*
 * NimbusStream SDK — NVENC AV1 Encoder
 *
 * AMD reference: sdk/video/encoders/GPUEncoderAV1.h
 * Namespace: nsdk::video (AMD: ssdk::video)
 *
 * Concrete AV1 encoder using NVIDIA NVENC.
 * Requires Ada Lovelace (RTX 40-series) or newer GPU.
 * Supports Main profile with 8-bit and 10-bit encoding.
 * HDR supported natively (10-bit in Main profile).
 *
 * AMD → NimbusStream mapping:
 *   GPUEncoderAV1            → NvencAV1Encoder
 *   AMFVideoEncoder_AV1      → NV_ENC_CODEC_AV1_GUID
 *   AMF_VIDEO_ENCODER_AV1_*  → NV_ENC_CONFIG_AV1 fields
 *   HDREncoder base          → HDR handled inline (EnableHDR sets pixelBitDepthMinus8)
 *
 * GPU: NVIDIA (NVENC via nvEncodeAPI.h, Ada Lovelace+)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "VideoEncodeEngine.h"

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // NvencAV1Encoder — AV1 encoder via NVENC
    //
    // AMD equivalent: ssdk::video::GPUEncoderAV1 (inherits HDREncoder)
    //   - AMD wraps AMFVideoEncoder_AV1 component
    //   - We configure NV_ENC_CODEC_AV1_GUID with NV_ENC_CONFIG_AV1
    //
    // AV1 specifics:
    //   - Only Main profile (supports both 8-bit and 10-bit)
    //   - Key frames instead of IDR (AV1 terminology)
    //   - Sequence header (OBU) instead of SPS/PPS
    //   - Ada Lovelace+ required for hardware AV1 encode
    // ─────────────────────────────────────────────────────────────────────────

    class NvencAV1Encoder : public VideoEncodeEngine
    {
    public:
        explicit NvencAV1Encoder(CUcontext cudaCtx);
        ~NvencAV1Encoder() override = default;

        // ── Pure virtual implementations ─────────────────────────────────────

        /// Returns "av1" (CODEC_AV1).
        const char* GetCodecName() const noexcept override;

        /// Configure AV1-specific NVENC parameters.
        /// Sets NV_ENC_CODEC_AV1_GUID, profile GUID, AV1 config struct.
        bool ConfigureCodecParams(NV_ENC_INITIALIZE_PARAMS& initParams) override;

        /// Map NV_ENC_PIC_TYPE from lock bitstream to SubframeType.
        /// Key→IDR, Intra-only→I, Inter→P for AV1 frame types.
        bool DetermineFrameType(
            const NV_ENC_LOCK_BITSTREAM& lockParams,
            transport_common::VideoFrame::SubframeType& type) const override;

        /// AV1 supports HDR natively (Ada Lovelace+ GPUs).
        bool IsHDRSupported() const noexcept override;

        /// Enable/disable HDR: sets 10-bit depth and SMPTE ST.2084 transfer.
        bool EnableHDR(bool enable) override;

        /// Retrieve sequence header (OBU) via NvEncGetSequenceParams.
        bool GetExtraData(std::vector<uint8_t>& extraData) override;

    private:
        NvencAV1Encoder(const NvencAV1Encoder&) = delete;
        NvencAV1Encoder& operator=(const NvencAV1Encoder&) = delete;

        /// AV1-specific codec config (embedded in m_EncodeConfig).
        NV_ENC_CONFIG_AV1   m_AV1Config = {};

        /// Whether HDR is currently enabled.
        bool m_HDREnabled = false;
    };

} // namespace nsdk::video

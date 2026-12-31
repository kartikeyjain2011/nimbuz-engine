/*
 * NimbusStream SDK — NVENC HEVC Encoder
 *
 * AMD reference: sdk/video/encoders/GPUEncoderHEVC.h
 * Namespace: nsdk::video (AMD: ssdk::video)
 *
 * Concrete HEVC (H.265) encoder using NVIDIA NVENC.
 * Supports Main and Main10 profiles.
 * HDR supported via Main10 profile on Pascal+ GPUs.
 *
 * AMD → NimbusStream mapping:
 *   GPUEncoderHEVC           → NvencHEVCEncoder
 *   AMFVideoEncoder_HEVC     → NV_ENC_CODEC_HEVC_GUID
 *   AMF_VIDEO_ENCODER_HEVC_* → NV_ENC_CONFIG_HEVC fields
 *   HDREncoder base          → HDR handled inline (EnableHDR sets pixelBitDepthMinus8)
 *
 * GPU: NVIDIA (NVENC via nvEncodeAPI.h)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "VideoEncodeEngine.h"

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // NvencHEVCEncoder — HEVC (H.265) encoder via NVENC
    //
    // AMD equivalent: ssdk::video::GPUEncoderHEVC (inherits HDREncoder)
    //   - AMD wraps AMFVideoEncoder_HEVC component
    //   - We configure NV_ENC_CODEC_HEVC_GUID with NV_ENC_CONFIG_HEVC
    //
    // HDR support:
    //   - Main10 profile enables 10-bit encoding (Pascal+)
    //   - EnableHDR sets pixelBitDepthMinus8=2 and SMPTE ST.2084 transfer
    //   - HDR metadata injected via SEI (mastering display + content light level)
    // ─────────────────────────────────────────────────────────────────────────

    class NvencHEVCEncoder : public VideoEncodeEngine
    {
    public:
        explicit NvencHEVCEncoder(CUcontext cudaCtx);
        ~NvencHEVCEncoder() override = default;

        // ── Pure virtual implementations ─────────────────────────────────────

        /// Returns "hevc" (CODEC_HEVC).
        const char* GetCodecName() const noexcept override;

        /// Configure HEVC-specific NVENC parameters.
        /// Sets NV_ENC_CODEC_HEVC_GUID, profile GUID, HEVC config struct.
        bool ConfigureCodecParams(NV_ENC_INITIALIZE_PARAMS& initParams) override;
        void ConfigurePicParams(NV_ENC_PIC_PARAMS& picParams, bool keyFrame) override;

        /// HDR10 has a fixed level, 5.2 in the Main tier: 60 Mbit/s (H.265 table A.9).
        uint32_t MaxBitrate() const noexcept override;

        /// Map NV_ENC_PIC_TYPE from lock bitstream to SubframeType.
        /// IDR, I, P, B mapping for HEVC NAL unit types.
        bool DetermineFrameType(
            const NV_ENC_LOCK_BITSTREAM& lockParams,
            transport_common::VideoFrame::SubframeType& type) const override;

        /// HEVC supports HDR via Main10 profile (Pascal+ GPUs).
        bool IsHDRSupported() const noexcept override;

        /// Enable/disable HDR: switches to Main10 profile, sets 10-bit depth,
        /// configures SMPTE ST.2084 PQ transfer characteristics.
        bool EnableHDR(bool enable) override;

        /// Retrieve VPS/SPS/PPS via NvEncGetSequenceParams.
        bool GetExtraData(std::vector<uint8_t>& extraData) override;

    private:
        NvencHEVCEncoder(const NvencHEVCEncoder&) = delete;
        NvencHEVCEncoder& operator=(const NvencHEVCEncoder&) = delete;

        /// Map HEVCProfile enum to NV_ENC_HEVC_PROFILE_*_GUID.
        static GUID ToNvEncHEVCProfileGUID(HEVCProfile profile);

        /// HEVC-specific codec config (embedded in m_EncodeConfig).
        NV_ENC_CONFIG_HEVC  m_HEVCConfig = {};

        /// Whether HDR is currently enabled.
        bool m_HDREnabled = false;

        // HDR10 static metadata, sent with every IDR.
        std::vector<uint8_t> m_MasteringSei;
        std::vector<uint8_t> m_LightLevelSei;
        NV_ENC_SEI_PAYLOAD   m_HdrSei[2] = {};
    };

} // namespace nsdk::video

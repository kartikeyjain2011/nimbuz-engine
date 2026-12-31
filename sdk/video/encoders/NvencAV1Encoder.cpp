/*
 * NimbusStream SDK — NVENC AV1 Encoder Implementation
 *
 * AMD reference: sdk/video/encoders/GPUEncoderAV1.cpp
 * Namespace: nsdk::video
 *
 * Implements AV1 encoding via NVIDIA NVENC C API.
 * Configures NV_ENC_CODEC_AV1_GUID with Main profile.
 * Requires Ada Lovelace (RTX 40-series) or newer GPU.
 * HDR supported natively via 10-bit encoding in Main profile.
 *
 * GPU: NVIDIA (NVENC via nvEncodeAPI.h, Ada Lovelace+)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "NvencAV1Encoder.h"

#include <cstring>
#include <algorithm>

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // Construction
    // ─────────────────────────────────────────────────────────────────────────

    NvencAV1Encoder::NvencAV1Encoder(CUcontext cudaCtx)
        : VideoEncodeEngine(cudaCtx)
    {
        std::memset(&m_AV1Config, 0, sizeof(m_AV1Config));
    }

    // ─────────────────────────────────────────────────────────────────────────
    // GetCodecName
    // ─────────────────────────────────────────────────────────────────────────

    const char* NvencAV1Encoder::GetCodecName() const noexcept
    {
        return CODEC_AV1;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // ConfigureCodecParams — AV1-specific NVENC configuration
    //
    // AMD equivalent: GPUEncoderAV1::Init() sets AMF_VIDEO_ENCODER_AV1_*
    // properties on the AMFComponent. We set NV_ENC_CONFIG_AV1 fields directly.
    //
    // AV1 specifics:
    //   - Only Main profile (handles both 8-bit and 10-bit)
    //   - Key frames instead of IDR (AV1 terminology)
    //   - Tile-based encoding for parallelism
    //   - Sequence header (OBU) instead of SPS/PPS
    //   - inputPixelBitDepthMinus8 for 10-bit HDR
    // ─────────────────────────────────────────────────────────────────────────

    bool NvencAV1Encoder::ConfigureCodecParams(NV_ENC_INITIALIZE_PARAMS& initParams)
    {
        // Set codec GUID to AV1
        initParams.encodeGUID = NV_ENC_CODEC_AV1_GUID;

        NV_ENC_CONFIG* encodeConfig = initParams.encodeConfig;
        if (encodeConfig == nullptr)
        {
            return false;
        }

        // AV1 only has Main profile on NVENC
        encodeConfig->profileGUID = NV_ENC_AV1_PROFILE_MAIN_GUID;

        // ── AV1-specific config ──────────────────────────────────────────────

        NV_ENC_CONFIG_AV1& av1 = encodeConfig->encodeCodecConfig.av1Config;
        m_AV1Config = av1; // Preserve preset defaults, then override

        // Pixel bit depth: 0 for 8-bit, 2 for 10-bit
        av1.pixelBitDepthMinus8 = (m_Config.bitDepth == 10) ? 2 : 0;
        av1.inputPixelBitDepthMinus8 = av1.pixelBitDepthMinus8;

        // Repeat sequence header with every key frame for error resilience.
        // AV1's sequence header (OBU) is the analogue of H.264/HEVC SPS/PPS, so
        // it is driven by the same EncoderConfig flag
        // (VIOS webrtc_out_enable_insert_sps_pps).
        av1.repeatSeqHdr = m_Config.insertSpsPps ? 1 : 0;

        // Key frame interval. Default (low-latency cloud gaming): matches
        // gopLength for a standard IDR-based GOP. When useVIOSKeyframeCadence is
        // enabled we apply the NVIDIA VIOS webrtc_out cadence instead:
        //   gopLength = iFrameInterval (webrtc_out_set_iframe_interval = 30)
        //   idrPeriod = idrInterval    (webrtc_out_set_idr_interval    = 256)
        if (m_Config.useVIOSKeyframeCadence)
        {
            encodeConfig->gopLength = m_Config.iFrameInterval;
            av1.idrPeriod           = m_Config.idrInterval;
        }
        else
        {
            av1.idrPeriod = m_Config.gopLength;
        }

        // Tile configuration: auto-select based on resolution
        // NVENC automatically determines optimal tile layout
        // For 4K+, multiple tiles enable parallel decode
        av1.numTileColumns = 0; // 0 = auto
        av1.numTileRows    = 0; // 0 = auto

        // AV1 level: auto-select based on resolution and framerate
        av1.level = NV_ENC_LEVEL_AV1_AUTOSELECT;
        av1.tier  = NV_ENC_TIER_AV1_0;

        // Film grain: not enabled (enableFilmGrainParams defaults to 0)
        // Note: SDK 12.0 AV1 config does not have disableFilmGrainSynthesis.
        // Film grain is opt-in via enableFilmGrainParams + filmGrainParams pointer.

        // Note: SDK 12.0 AV1 config does not have enableLTR/ltrNumFrames.
        // LTR support for AV1 was added in SDK 13.0.
        // For error resilience in AV1, rely on intra refresh (configured above).

        // ── Rate control ─────────────────────────────────────────────────────

        NV_ENC_RC_PARAMS& rc = encodeConfig->rcParams;
        rc.rateControlMode  = ToNvEncRCMode(m_Config.rateControl);
        rc.averageBitRate   = m_Config.averageBitRate;
        rc.maxBitRate       = m_Config.maxBitRate;
        // See NvencH264Encoder: ConfigureCodecParams runs after the base class
        // derives the single-frame VBV, so 0 here would discard it.
        if (m_Config.vbvBufferSize > 0)
        {
            rc.vbvBufferSize   = m_Config.vbvBufferSize;
            rc.vbvInitialDelay = m_Config.vbvBufferSize;
        }

        // Adaptive quantization
        if (m_Config.enableSpatialAQ)
        {
            rc.enableAQ     = 1;
            rc.aqStrength   = m_Config.aqStrength;
        }
        if (m_Config.enableTemporalAQ)
        {
            rc.enableTemporalAQ = 1;
        }

        // Multi-pass encoding
        rc.multiPass = static_cast<NV_ENC_MULTI_PASS>(m_Config.multiPass);

        // Min/Max QP for quality bounds. EncoderConfig QPs are on the H.264/HEVC
        // 0-51 scale; NVENC AV1 QPs are 0-255 (FFmpeg nvenc.c: qmax 255 for AV1),
        // so scale by 5. 51 is the H.264/HEVC ceiling, i.e. "no cap": enabling
        // maxQP there would pin AV1 at 255/5 and override CBR rate control.
        // NV_ENC_QP layout is { qpInterP, qpInterB, qpIntra }.
        if (m_Config.enableQPRange)
        {
            static constexpr uint32_t kH26xCeil = 51;
            static constexpr uint32_t kScale = 5;
            const auto toAv1 = [](uint32_t qp) -> uint32_t { return (qp < kH26xCeil ? qp : 51u) * kScale; };

            rc.enableMinQP = 1;
            rc.minQP.qpInterP = toAv1(m_Config.qpMinP);
            rc.minQP.qpInterB = toAv1(m_Config.qpMinP);
            rc.minQP.qpIntra  = toAv1(m_Config.qpMinI);

            const bool capped = m_Config.qpMaxI < kH26xCeil || m_Config.qpMaxP < kH26xCeil;
            rc.enableMaxQP = capped ? 1 : 0;
            if (capped)
            {
                rc.maxQP.qpInterP = toAv1(m_Config.qpMaxP);
                rc.maxQP.qpInterB = toAv1(m_Config.qpMaxP);
                rc.maxQP.qpIntra  = toAv1(m_Config.qpMaxI);
            }
        }

        // ── GOP ──────────────────────────────────────────────────────────────

        // The VIOS cadence branch above already set gopLength to iFrameInterval;
        // re-assigning unconditionally would discard it and leave idrPeriod
        // (256) paired with the default gopLength, which is not a cadence NVIDIA
        // specifies.
        if (!m_Config.useVIOSKeyframeCadence)
        {
            encodeConfig->gopLength = m_Config.gopLength;
        }
        encodeConfig->frameIntervalP = m_Config.bFrames + 1;

        // Store back
        m_AV1Config = av1;

        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // DetermineFrameType — classify encoded frame from lock bitstream output
    //
    // AMD equivalent: GPUEncoderAV1::DetermineFrameType reads
    //   AMF_VIDEO_ENCODER_AV1_OUTPUT_FRAME_TYPE from AMFBuffer
    // We read NV_ENC_LOCK_BITSTREAM::pictureType directly.
    //
    // AV1 frame type mapping:
    //   NV_ENC_PIC_TYPE_IDR → Key frame (IDR equivalent in AV1)
    //   NV_ENC_PIC_TYPE_I   → Intra-only frame
    //   NV_ENC_PIC_TYPE_P   → Inter frame
    //   NV_ENC_PIC_TYPE_B   → Not used in low-latency AV1
    // ─────────────────────────────────────────────────────────────────────────

    bool NvencAV1Encoder::DetermineFrameType(
        const NV_ENC_LOCK_BITSTREAM& lockParams,
        transport_common::VideoFrame::SubframeType& type) const
    {
        switch (lockParams.pictureType)
        {
        case NV_ENC_PIC_TYPE_IDR:
            // AV1 key frame (equivalent to IDR in H.264/HEVC)
            type = transport_common::VideoFrame::SubframeType::IDR;
            break;
        case NV_ENC_PIC_TYPE_I:
            // AV1 intra-only frame
            type = transport_common::VideoFrame::SubframeType::I;
            break;
        case NV_ENC_PIC_TYPE_P:
            // AV1 inter frame (single reference)
            type = transport_common::VideoFrame::SubframeType::P;
            break;
        case NV_ENC_PIC_TYPE_B:
            // AV1 inter frame (multiple references)
            type = transport_common::VideoFrame::SubframeType::B;
            break;
        default:
            type = transport_common::VideoFrame::SubframeType::UNKNOWN;
            break;
        }
        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // IsHDRSupported — AV1 supports HDR natively on Ada Lovelace+ GPUs
    // ─────────────────────────────────────────────────────────────────────────

    bool NvencAV1Encoder::IsHDRSupported() const noexcept
    {
        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // EnableHDR — switch between 8-bit SDR and 10-bit HDR
    //
    // AMD equivalent: GPUEncoderAV1::ToggleHDR sets:
    //   AMF_VIDEO_ENCODER_AV1_COLOR_BIT_DEPTH = 10
    //   AMF_VIDEO_ENCODER_AV1_OUTPUT_TRANSFER_CHARACTERISTIC = SMPTE2084
    //   AMF_VIDEO_ENCODER_AV1_OUTPUT_COLOR_PRIMARIES = BT2020
    //
    // AV1 Main profile supports both 8-bit and 10-bit, so no profile
    // change is needed (unlike HEVC Main→Main10).
    // ─────────────────────────────────────────────────────────────────────────

    bool NvencAV1Encoder::EnableHDR(bool enable)
    {
        if (m_HDREnabled == enable)
        {
            return true;
        }

        m_HDREnabled = enable;

        if (m_Encoder == nullptr)
        {
            // Not yet initialized — settings will be applied in ConfigureCodecParams
            return true;
        }

        // Reconfigure the encode session with updated HDR settings
        NV_ENC_RECONFIGURE_PARAMS reconfig = {};
        reconfig.version = NV_ENC_RECONFIGURE_PARAMS_VER;
        reconfig.reInitEncodeParams = m_InitParams;
        reconfig.forceIDR = 1;

        NV_ENC_CONFIG_AV1& av1 = reconfig.reInitEncodeParams.encodeConfig->encodeCodecConfig.av1Config;

        if (enable)
        {
            // Switch to 10-bit encoding
            av1.pixelBitDepthMinus8      = 2;
            av1.inputPixelBitDepthMinus8 = 2;
        }
        else
        {
            // Switch back to 8-bit encoding
            av1.pixelBitDepthMinus8      = 0;
            av1.inputPixelBitDepthMinus8 = 0;
        }

        // AV1 Main profile handles both 8-bit and 10-bit — no profile GUID change

        NVENCSTATUS status = m_NvEncFn.nvEncReconfigureEncoder(m_Encoder, &reconfig);
        if (status != NV_ENC_SUCCESS)
        {
            m_HDREnabled = !enable; // Revert on failure
            return false;
        }

        // Update stored config
        m_AV1Config = av1;
        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // GetExtraData — retrieve sequence header (OBU) via NvEncGetSequenceParams
    //
    // AMD equivalent: GPUEncoderAV1::GetExtraData reads
    //   AMF_VIDEO_ENCODER_AV1_EXTRA_DATA from AMFComponent
    // We call nvEncGetSequenceParams directly on the NVENC session.
    // AV1 returns a Sequence Header OBU instead of SPS/PPS.
    // ─────────────────────────────────────────────────────────────────────────

    bool NvencAV1Encoder::GetExtraData(std::vector<uint8_t>& extraData)
    {
        if (m_Encoder == nullptr)
        {
            return false;
        }

        NV_ENC_SEQUENCE_PARAM_PAYLOAD seqPayload = {};
        seqPayload.version = NV_ENC_SEQUENCE_PARAM_PAYLOAD_VER;

        // AV1 sequence header OBU is typically small
        constexpr uint32_t kMaxSeqHdrLen = 1024;
        std::vector<uint8_t> headerBuffer(kMaxSeqHdrLen, 0);
        uint32_t outSize = 0;

        seqPayload.spsppsBuffer         = headerBuffer.data();
        seqPayload.inBufferSize         = kMaxSeqHdrLen;
        seqPayload.outSPSPPSPayloadSize = &outSize;

        NVENCSTATUS status = m_NvEncFn.nvEncGetSequenceParams(m_Encoder, &seqPayload);
        if (status != NV_ENC_SUCCESS)
        {
            return false;
        }

        extraData.assign(headerBuffer.begin(), headerBuffer.begin() + outSize);
        return true;
    }

} // namespace nsdk::video

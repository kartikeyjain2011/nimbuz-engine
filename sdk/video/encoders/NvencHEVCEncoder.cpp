/*
 * NimbusStream SDK — NVENC HEVC Encoder Implementation
 *
 * AMD reference: sdk/video/encoders/GPUEncoderHEVC.cpp
 * Namespace: nsdk::video
 *
 * Implements HEVC (H.265) encoding via NVIDIA NVENC C API.
 * Configures NV_ENC_CODEC_HEVC_GUID with Main/Main10 profiles.
 * HDR support via Main10 profile with 10-bit encoding (Pascal+).
 *
 * GPU: NVIDIA (NVENC via nvEncodeAPI.h)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "NvencHEVCEncoder.h"
#include "HDREncoder.h"

#include <cstring>
#include <algorithm>

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // Construction
    // ─────────────────────────────────────────────────────────────────────────

    NvencHEVCEncoder::NvencHEVCEncoder(CUcontext cudaCtx)
        : VideoEncodeEngine(cudaCtx)
    {
        std::memset(&m_HEVCConfig, 0, sizeof(m_HEVCConfig));
    }

    // ─────────────────────────────────────────────────────────────────────────
    // GetCodecName
    // ─────────────────────────────────────────────────────────────────────────

    const char* NvencHEVCEncoder::GetCodecName() const noexcept
    {
        return CODEC_HEVC;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // ConfigureCodecParams — HEVC-specific NVENC configuration
    //
    // AMD equivalent: GPUEncoderHEVC::Init() sets AMF_VIDEO_ENCODER_HEVC_*
    // properties on the AMFComponent. We set NV_ENC_CONFIG_HEVC fields directly.
    //
    // Cloud gaming settings:
    //   - Profile: Main (SDR) or Main10 (HDR)
    //   - Standard IDR-based GOP (gopLength=120, idrPeriod=gopLength)
    //   - CTB-based coding (64x64 coding tree blocks)
    //   - repeatSPSPPS for error recovery
    //   - Min/Max QP range for quality control
    // ─────────────────────────────────────────────────────────────────────────

    uint32_t NvencHEVCEncoder::MaxBitrate() const noexcept
    {
        return m_Config.hdrType != HDRType::NONE ? 60'000'000u : VideoEncodeEngine::MaxBitrate();
    }

    bool NvencHEVCEncoder::ConfigureCodecParams(NV_ENC_INITIALIZE_PARAMS& initParams)
    {
        // Set codec GUID to HEVC
        initParams.encodeGUID = NV_ENC_CODEC_HEVC_GUID;

        NV_ENC_CONFIG* encodeConfig = initParams.encodeConfig;
        if (encodeConfig == nullptr)
        {
            return false;
        }

        // Determine profile: Main10 if HDR/10-bit, Main otherwise
        HEVCProfile profile = HEVCProfile::MAIN;
        if (m_Config.bitDepth == 10 || m_Config.hdrType != HDRType::NONE)
        {
            profile = HEVCProfile::MAIN10;
        }

        // Set profile GUID
        encodeConfig->profileGUID = ToNvEncHEVCProfileGUID(profile);

        // ── HEVC-specific config ─────────────────────────────────────────────

        NV_ENC_CONFIG_HEVC& hevc = encodeConfig->encodeCodecConfig.hevcConfig;
        m_HEVCConfig = hevc; // Preserve preset defaults, then override

        // Repeat VPS/SPS/PPS with every IDR for error resilience.
        // Driven by EncoderConfig (VIOS webrtc_out_enable_insert_sps_pps).
        hevc.repeatSPSPPS = m_Config.insertSpsPps ? 1 : 0;

        // Pixel bit depth: 0 for 8-bit, 2 for 10-bit (pixelBitDepthMinus8)
        // SDK 12.0: single bitfield controls both input and output bit depth
        hevc.pixelBitDepthMinus8 = (m_Config.bitDepth == 10) ? 2 : 0;

        // ── HDR10 VUI colour signalling (NVENC PG v13.0 §HDR) ────────────────
        // When encoding HDR10 we must write the colour-description into the
        // bitstream VUI so the decoder/display interprets the samples as
        // BT.2020 + SMPTE ST.2084 (PQ). Without this the stream is decoded as
        // SDR Rec.709 and looks washed out. Enum values verified against the
        // vendored nvEncodeAPI.h: BT2020=9, SMPTE2084(PQ)=16, BT2020_NCL=9.
        // (Mastering-display / MaxCLL SEI are carried separately per-frame; the
        // VUI colour description is the mandatory baseline HDR10 signalling.)
        const bool hdr10 = (profile == HEVCProfile::MAIN10) &&
                           (m_Config.hdrType != HDRType::NONE);
        m_MasteringSei.clear();
        m_LightLevelSei.clear();
        if (hdr10)
        {
            // One fixed HDR10 profile for every player: BT.2020 primaries, D65,
            // 0.005 to 1000 nits. 0/0 is "unknown" for MaxCLL/MaxFALL, which a
            // live desktop cannot know in advance (CTA-861.3).
            HDREncoder metadata;
            metadata.SetMasteringDisplay({{35400, 8500, 6550}, {14600, 39850, 2300},
                                          15635, 16450, 10000000, 50});
            metadata.SetContentLightLevel({0, 0});
            m_MasteringSei = metadata.BuildMasteringDisplaySEI();
            m_LightLevelSei = metadata.BuildContentLightLevelSEI();

            NV_ENC_CONFIG_HEVC_VUI_PARAMETERS& vui = hevc.hevcVUIParameters;
            vui.videoSignalTypePresentFlag   = 1;
            vui.videoFullRangeFlag           = 0;  // studio/limited range (HDR10 std)
            vui.colourDescriptionPresentFlag = 1;
            vui.colourPrimaries        = NV_ENC_VUI_COLOR_PRIMARIES_BT2020;
            vui.transferCharacteristics= NV_ENC_VUI_TRANSFER_CHARACTERISTIC_SMPTE2084;
            vui.colourMatrix           = NV_ENC_VUI_MATRIX_COEFFS_BT2020_NCL;
        }
        else if (IsRgbInput())
        {
            DescribeSdrRgbInput(hevc.hevcVUIParameters);
        }

        // IDR period. Default (low-latency cloud gaming): matches gopLength for
        // a standard IDR-based GOP (AMD: NUM_GOPS_PER_IDR = 1, NVIDIA:
        // idrPeriod = gopLength). When useVIOSKeyframeCadence is enabled we
        // apply the NVIDIA VIOS webrtc_out cadence instead:
        //   gopLength  = iFrameInterval (webrtc_out_set_iframe_interval = 30)
        //   idrPeriod  = idrInterval    (webrtc_out_set_idr_interval    = 256)
        if (m_Config.useVIOSKeyframeCadence)
        {
            encodeConfig->gopLength = m_Config.iFrameInterval;
            hevc.idrPeriod          = m_Config.idrInterval;
        }
        else
        {
            hevc.idrPeriod = m_Config.gopLength;
        }

        // Disable deblocking filter override (use encoder default)
        hevc.disableDeblockAcrossSliceBoundary = 0;

        // HEVC tier: Main tier (sufficient for cloud gaming bitrates)
        hevc.tier = NV_ENC_TIER_HEVC_MAIN;

        // Level: auto-select based on resolution and framerate
        // HDR10 uses the fixed level its WebRTC offer states (level-id=156 in
        // BuildVideoRtpCaps): the payloader rejects a stream whose level differs,
        // and automatic selection changes it with every resolution switch.
        hevc.level = hdr10 ? NV_ENC_LEVEL_HEVC_52 : NV_ENC_LEVEL_AUTOSELECT;

        // Min/Max CU size: let NVENC decide (0 = auto)
        hevc.minCUSize = NV_ENC_HEVC_CUSIZE_AUTOSELECT;
        hevc.maxCUSize = NV_ENC_HEVC_CUSIZE_AUTOSELECT;

        // Long-term reference frames for error resilience
        // Per NVIDIA NVENC PG v13.0 §8.13: LTR frames persist in DPB.
        if (m_Config.enableLTR)
        {
            hevc.enableLTR      = 1;
            hevc.ltrNumFrames   = m_Config.maxLTRFrames;
        }

        // ── Intra Refresh — NVIDIA NVENC PG v13.0 §8.13 ─────────────────
        // "When using infinite GOP length, no intra frames are transmitted
        //  and intra refresh may be a useful mechanism for recovery from
        //  transmission errors."
        // NVIDIA's automatic error recovery for infinite GOP streaming.
        if (m_Config.enableIntraRefresh)
        {
            hevc.enableIntraRefresh = 1;
            hevc.intraRefreshPeriod = m_Config.intraRefreshPeriod;
            hevc.intraRefreshCnt    = m_Config.intraRefreshCnt;
            hevc.singleSliceIntraRefresh = 1;
        }

        // Increase DPB size for LTR + invalidation fallback
        if (m_Config.enableLTR || m_Config.enableIntraRefresh)
        {
            hevc.maxNumRefFramesInDPB = std::max(hevc.maxNumRefFramesInDPB, (uint32_t)4);
        }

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

        // ── CBR filler-data insertion — NVENC PG v13.0 / nvEncodeAPI.h ──────
        // hevcConfig.enableFillerDataInsertion: pads CBR frames so the on-wire
        // bitrate HOLDS the target even on static/low-motion content (idle
        // desktop / loading screens), instead of collapsing to ~0.5-2 Mbps.
        // Takes effect only in CBR modes (per nvEncodeAPI.h field doc).
        // Gated on EncoderConfig::enableFillerData (default false): for WebRTC
        // the padding is real RTP payload and prevents the stream from ever
        // falling below the CBR target, which defeats congestion control.
        const bool useFillerData =
            m_Config.enableFillerData &&
            (rc.rateControlMode == NV_ENC_PARAMS_RC_CBR ||
             rc.rateControlMode == NV_ENC_PARAMS_RC_CBR_HQ ||
             rc.rateControlMode == NV_ENC_PARAMS_RC_CBR_LOWDELAY_HQ);
        // Preset configuration may already carry this field. Respect the
        // product setting in both directions so WebRTC does not inherit a
        // padded-CBR bitrate floor from a preset.
        hevc.enableFillerDataInsertion = useFillerData ? 1 : 0;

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

        // Min/Max QP for quality bounds (HEVC range: 0-51).
        // NVIDIA VIOS webrtc_video_quality_tunning derived, now driven by
        // EncoderConfig (see VideoQualityTuning). NV_ENC_QP layout is
        // { qpInterP, qpInterB, qpIntra }; we map VIOS QP_P -> inter and
        // QP_I -> intra, clamped to the HEVC ceiling of 51.
        if (m_Config.enableQPRange)
        {
            constexpr uint32_t kCeil = 51;
            const uint32_t minI = (m_Config.qpMinI < kCeil) ? m_Config.qpMinI : kCeil;
            const uint32_t maxI = (m_Config.qpMaxI < kCeil) ? m_Config.qpMaxI : kCeil;
            const uint32_t minP = (m_Config.qpMinP < kCeil) ? m_Config.qpMinP : kCeil;
            const uint32_t maxP = (m_Config.qpMaxP < kCeil) ? m_Config.qpMaxP : kCeil;

            rc.enableMinQP = 1;
            rc.enableMaxQP = 1;
            rc.minQP.qpInterP = minP; rc.minQP.qpInterB = minP; rc.minQP.qpIntra = minI;
            rc.maxQP.qpInterP = maxP; rc.maxQP.qpInterB = maxP; rc.maxQP.qpIntra = maxI;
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
        m_HEVCConfig = hevc;

        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // DetermineFrameType — classify encoded frame from lock bitstream output
    //
    // AMD equivalent: GPUEncoderHEVC::DetermineFrameType reads
    //   AMF_VIDEO_ENCODER_HEVC_OUTPUT_DATA_TYPE from AMFBuffer
    // We read NV_ENC_LOCK_BITSTREAM::pictureType directly.
    //
    // Note: HEVC does not have B-frames in low-latency mode, but we handle
    // the case for completeness.
    // ─────────────────────────────────────────────────────────────────────────

    bool NvencHEVCEncoder::DetermineFrameType(
        const NV_ENC_LOCK_BITSTREAM& lockParams,
        transport_common::VideoFrame::SubframeType& type) const
    {
        switch (lockParams.pictureType)
        {
        case NV_ENC_PIC_TYPE_IDR:
            type = transport_common::VideoFrame::SubframeType::IDR;
            break;
        case NV_ENC_PIC_TYPE_I:
            type = transport_common::VideoFrame::SubframeType::I;
            break;
        case NV_ENC_PIC_TYPE_P:
            type = transport_common::VideoFrame::SubframeType::P;
            break;
        case NV_ENC_PIC_TYPE_B:
            type = transport_common::VideoFrame::SubframeType::B;
            break;
        default:
            type = transport_common::VideoFrame::SubframeType::UNKNOWN;
            break;
        }
        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // IsHDRSupported — HEVC Main10 supports HDR on Pascal+ GPUs
    // ─────────────────────────────────────────────────────────────────────────

    bool NvencHEVCEncoder::IsHDRSupported() const noexcept
    {
        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // EnableHDR — switch between SDR (Main) and HDR (Main10)
    //
    // AMD equivalent: GPUEncoderHEVC::ToggleHDR sets:
    //   AMF_VIDEO_ENCODER_HEVC_COLOR_BIT_DEPTH = 10
    //   AMF_VIDEO_ENCODER_HEVC_OUTPUT_TRANSFER_CHARACTERISTIC = SMPTE2084
    //   AMF_VIDEO_ENCODER_HEVC_OUTPUT_COLOR_PRIMARIES = BT2020
    //
    // We modify the HEVC config struct fields. Changes take effect on next
    // NvEncReconfigureEncoder call or session re-init.
    // ─────────────────────────────────────────────────────────────────────────

    bool NvencHEVCEncoder::EnableHDR(bool enable)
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

        NV_ENC_CONFIG_HEVC& hevc = reconfig.reInitEncodeParams.encodeConfig->encodeCodecConfig.hevcConfig;

        if (enable)
        {
            // Switch to 10-bit Main10 profile
            // SDK 12.0: pixelBitDepthMinus8 is the only bit depth field
            hevc.pixelBitDepthMinus8 = 2;
            reconfig.reInitEncodeParams.encodeConfig->profileGUID = NV_ENC_HEVC_PROFILE_MAIN10_GUID;
            // HDR10 colour description in the VUI (BT.2020 + ST.2084 PQ).
            NV_ENC_CONFIG_HEVC_VUI_PARAMETERS& vui = hevc.hevcVUIParameters;
            vui.videoSignalTypePresentFlag   = 1;
            vui.videoFullRangeFlag           = 0;
            vui.colourDescriptionPresentFlag = 1;
            vui.colourPrimaries        = NV_ENC_VUI_COLOR_PRIMARIES_BT2020;
            vui.transferCharacteristics= NV_ENC_VUI_TRANSFER_CHARACTERISTIC_SMPTE2084;
            vui.colourMatrix           = NV_ENC_VUI_MATRIX_COEFFS_BT2020_NCL;
        }
        else
        {
            // Switch back to 8-bit Main profile
            hevc.pixelBitDepthMinus8 = 0;
            reconfig.reInitEncodeParams.encodeConfig->profileGUID = NV_ENC_HEVC_PROFILE_MAIN_GUID;
            // Restore SDR Rec.709 colour description.
            NV_ENC_CONFIG_HEVC_VUI_PARAMETERS& vui = hevc.hevcVUIParameters;
            vui.transferCharacteristics = NV_ENC_VUI_TRANSFER_CHARACTERISTIC_BT709;
            vui.colourPrimaries         = NV_ENC_VUI_COLOR_PRIMARIES_BT709;
            vui.colourMatrix            = NV_ENC_VUI_MATRIX_COEFFS_BT709;
        }

        NVENCSTATUS status = m_NvEncFn.nvEncReconfigureEncoder(m_Encoder, &reconfig);
        if (status != NV_ENC_SUCCESS)
        {
            m_HDREnabled = !enable; // Revert on failure
            return false;
        }

        // Update stored config
        m_HEVCConfig = hevc;
        return true;
    }

    void NvencHEVCEncoder::ConfigurePicParams(NV_ENC_PIC_PARAMS& picParams, bool keyFrame)
    {
        if (!keyFrame || m_MasteringSei.empty()) return;
        // H.265 Annex D: 137 mastering display colour volume, 144 light level.
        m_HdrSei[0] = {static_cast<uint32_t>(m_MasteringSei.size()), 137, m_MasteringSei.data()};
        m_HdrSei[1] = {static_cast<uint32_t>(m_LightLevelSei.size()), 144, m_LightLevelSei.data()};
        picParams.codecPicParams.hevcPicParams.seiPayloadArray = m_HdrSei;
        picParams.codecPicParams.hevcPicParams.seiPayloadArrayCnt = 2;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // GetExtraData — retrieve VPS/SPS/PPS via NvEncGetSequenceParams
    //
    // AMD equivalent: GPUEncoderHEVC::GetExtraData reads
    //   AMF_VIDEO_ENCODER_HEVC_EXTRADATA from AMFComponent
    // We call nvEncGetSequenceParams directly on the NVENC session.
    // HEVC extra data includes VPS + SPS + PPS (larger than H.264).
    // ─────────────────────────────────────────────────────────────────────────

    bool NvencHEVCEncoder::GetExtraData(std::vector<uint8_t>& extraData)
    {
        if (m_Encoder == nullptr)
        {
            return false;
        }

        NV_ENC_SEQUENCE_PARAM_PAYLOAD seqPayload = {};
        seqPayload.version = NV_ENC_SEQUENCE_PARAM_PAYLOAD_VER;

        // HEVC VPS+SPS+PPS is typically larger than H.264 SPS+PPS
        constexpr uint32_t kMaxSeqHdrLen = 2048;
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

    // ─────────────────────────────────────────────────────────────────────────
    // ToNvEncHEVCProfileGUID — map HEVCProfile enum to NVENC GUID
    // ─────────────────────────────────────────────────────────────────────────

    GUID NvencHEVCEncoder::ToNvEncHEVCProfileGUID(HEVCProfile profile)
    {
        switch (profile)
        {
        case HEVCProfile::MAIN:
            return NV_ENC_HEVC_PROFILE_MAIN_GUID;
        case HEVCProfile::MAIN10:
            return NV_ENC_HEVC_PROFILE_MAIN10_GUID;
        case HEVCProfile::MAIN_444:
            return NV_ENC_HEVC_PROFILE_FREXT_GUID;
        default:
            return NV_ENC_HEVC_PROFILE_MAIN_GUID;
        }
    }

} // namespace nsdk::video

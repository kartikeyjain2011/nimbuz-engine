/*
 * NimbusStream SDK — NVENC H.264 Encoder Implementation
 *
 * AMD reference: sdk/video/encoders/GPUEncoderH264.cpp
 * Namespace: nsdk::video
 *
 * Implements H.264 (AVC) encoding via NVIDIA NVENC C API.
 * Configures NV_ENC_CODEC_H264_GUID with Baseline/Main/High profiles,
 * standard IDR-based GOP, and LTR for error resilience.
 *
 * GPU: NVIDIA (NVENC via nvEncodeAPI.h)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "NvencH264Encoder.h"

#include <cstring>
#include <algorithm>

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // Construction
    // ─────────────────────────────────────────────────────────────────────────

    NvencH264Encoder::NvencH264Encoder(CUcontext cudaCtx)
        : VideoEncodeEngine(cudaCtx)
    {
        std::memset(&m_H264Config, 0, sizeof(m_H264Config));
    }

    // ─────────────────────────────────────────────────────────────────────────
    // GetCodecName
    // ─────────────────────────────────────────────────────────────────────────

    const char* NvencH264Encoder::GetCodecName() const noexcept
    {
        return CODEC_H264;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // ConfigureCodecParams — H.264-specific NVENC configuration
    //
    // AMD equivalent: GPUEncoderH264::Init() sets AMF_VIDEO_ENCODER_* properties
    // We set NV_ENC_CONFIG_H264 fields directly in the NVENC config struct.
    //
    // Cloud gaming settings:
    //   - Profile: Main (default), configurable via EncoderConfig
    //   - Standard IDR-based GOP (idrPeriod = gopLength)
    //   - Slice mode for parallel decode
    //   - Low-latency: repeatSPSPPS for error recovery
    // ─────────────────────────────────────────────────────────────────────────

    bool NvencH264Encoder::ConfigureCodecParams(NV_ENC_INITIALIZE_PARAMS& initParams)
    {
        // Set codec GUID to H.264
        initParams.encodeGUID = NV_ENC_CODEC_H264_GUID;

        // Access the encode config (already allocated by base class Init)
        NV_ENC_CONFIG* encodeConfig = initParams.encodeConfig;
        if (encodeConfig == nullptr)
        {
            return false;
        }

        // Determine profile from EncoderConfig
        H264Profile profile = H264Profile::MAIN;
        const char* codecStr = m_Config.codec;
        if (codecStr != nullptr && std::strcmp(codecStr, "avc") == 0)
        {
            // Default to Main; could be extended to read from config
            profile = H264Profile::MAIN;
        }

        // Set profile GUID
        encodeConfig->profileGUID = ToNvEncH264ProfileGUID(profile);

        // ── H.264-specific config ────────────────────────────────────────────

        NV_ENC_CONFIG_H264& h264 = encodeConfig->encodeCodecConfig.h264Config;
        m_H264Config = h264; // Preserve preset defaults, then override

        // Repeat SPS/PPS with every IDR for error resilience.
        // Ensures decoder can resync without out-of-band parameter sets.
        // Driven by EncoderConfig (VIOS webrtc_out_enable_insert_sps_pps).
        h264.repeatSPSPPS = m_Config.insertSpsPps ? 1 : 0;

        // Disable access unit delimiters (not needed for cloud gaming transport)
        h264.disableDeblockingFilterIDC = 0;

        // IDR period. Default (low-latency cloud gaming): matches gopLength for
        // a standard IDR-based GOP (AMD: NUM_GOPS_PER_IDR = 1, NVIDIA:
        // idrPeriod = gopLength). When useVIOSKeyframeCadence is enabled we
        // apply the NVIDIA VIOS webrtc_out cadence instead:
        //   gopLength = iFrameInterval (webrtc_out_set_iframe_interval = 30)
        //   idrPeriod = idrInterval    (webrtc_out_set_idr_interval    = 256)
        if (m_Config.useVIOSKeyframeCadence)
        {
            encodeConfig->gopLength = m_Config.iFrameInterval;
            h264.idrPeriod          = m_Config.idrInterval;
        }
        else
        {
            h264.idrPeriod = m_Config.gopLength;
        }

        // Slice mode: one slice per frame (simplest for WebRTC transport)
        // sliceMode=0 means macroblock-based, sliceModeData=0 means single slice
        h264.sliceMode     = 0;
        h264.sliceModeData = 0;

        // Configure rate control in the RC params
        NV_ENC_RC_PARAMS& rc = encodeConfig->rcParams;
        rc.rateControlMode  = ToNvEncRCMode(m_Config.rateControl);
        rc.averageBitRate   = m_Config.averageBitRate;
        rc.maxBitRate       = m_Config.maxBitRate;
        // Only override the VBV when the caller asked for an explicit size.
        // ConfigureCodecParams runs AFTER VideoEncodeEngine has derived the
        // single-frame VBV from bitrate/framerate, so assigning the raw config
        // value unconditionally would reset it to 0 (the "auto" sentinel) and
        // hand NVENC a driver default that lets frame sizes spike on motion.
        if (m_Config.vbvBufferSize > 0)
        {
            rc.vbvBufferSize   = m_Config.vbvBufferSize;
            rc.vbvInitialDelay = m_Config.vbvBufferSize;
        }

        // ── CBR filler-data insertion — NVENC PG v13.0 / nvEncodeAPI.h ──────
        // h264Config.enableFillerDataInsertion (verified in vendored
        // third_party/NvCodecSDK/Interface/nvEncodeAPI.h):
        //   "Set to 1 to enable insertion of filler data in the bitstream.
        //    This flag will take effect only when one of the CBR rate control
        //    modes (NV_ENC_PARAMS_RC_CBR, NV_ENC_PARAMS_RC_CBR_HQ, ...) is used."
        // Filler pads every access unit up to the per-frame budget, so the
        // encoder holds the CBR target on the wire regardless of scene
        // complexity. For a fixed-rate contribution feed that is the point; for
        // WebRTC it is harmful, because the padding is real RTP payload and the
        // stream can then never fall below the target no matter how congested
        // the path is. Gated on EncoderConfig::enableFillerData, default false.
        const bool useFillerData =
            m_Config.enableFillerData &&
            (rc.rateControlMode == NV_ENC_PARAMS_RC_CBR ||
             rc.rateControlMode == NV_ENC_PARAMS_RC_CBR_HQ ||
             rc.rateControlMode == NV_ENC_PARAMS_RC_CBR_LOWDELAY_HQ);
        // Preset configuration is copied into h264 before this function runs.
        // Explicitly clear the field as well as setting it: leaving it untouched
        // when the product config says false lets a preset force a 25 Mbps
        // floor by padding every access unit, overwhelming WebRTC pacing.
        h264.enableFillerDataInsertion = useFillerData ? 1 : 0;

        // Adaptive quantization for better visual quality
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

        // Min/Max QP for quality bounds (H.264 range: 0-51).
        // NVIDIA VIOS webrtc_video_quality_tunning derived, driven by
        // EncoderConfig (see VideoQualityTuning). NV_ENC_QP layout is
        // { qpInterP, qpInterB, qpIntra }; VIOS QP_P -> inter, QP_I -> intra,
        // clamped to the H.264 ceiling of 51.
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

        // GOP length (number of frames between I-frames). The VIOS cadence
        // branch above already set this to iFrameInterval; re-assigning
        // unconditionally here would silently discard it and leave idrPeriod
        // (256) paired with the default gopLength, which is not a cadence
        // NVIDIA specifies.
        if (!m_Config.useVIOSKeyframeCadence)
        {
            encodeConfig->gopLength = m_Config.gopLength;
        }

        // No B-frames for low-latency cloud gaming
        encodeConfig->frameIntervalP = m_Config.bFrames + 1;

        // Long-term reference frames for error resilience
        // Per NVIDIA NVENC PG v13.0 §8.13: LTR frames persist in DPB.
        // When recent frames are invalidated via NvEncInvalidateRefFrames,
        // the encoder falls back to LTR instead of encoding full intra.
        if (m_Config.enableLTR)
        {
            h264.enableLTR      = 1;
            h264.ltrNumFrames   = m_Config.maxLTRFrames;
        }

        // ── Intra Refresh — NVIDIA NVENC PG v13.0 §8.13 ─────────────────
        // "When using infinite GOP length, no intra frames are transmitted
        //  and intra refresh may be a useful mechanism for recovery from
        //  transmission errors."
        //
        // This is NVIDIA's automatic error recovery for infinite GOP streaming.
        // NOT PLI/FIR (NVIDIA hardware ignores those — Jetson Forum #319543).
        // Gradually replaces macroblocks with intra-coded ones over
        // intraRefreshCnt frames, every intraRefreshPeriod frames.
        // No bitrate spikes. No feedback channel needed.
        if (m_Config.enableIntraRefresh)
        {
            h264.enableIntraRefresh = 1;
            h264.intraRefreshPeriod = m_Config.intraRefreshPeriod;
            h264.intraRefreshCnt    = m_Config.intraRefreshCnt;
            // Single slice intra refresh avoids multiple slices per frame
            // which simplifies the WebRTC RTP packetizer path.
            h264.singleSliceIntraRefresh = 1;
        }

        // Increase DPB size when using LTR + invalidation.
        // Per NVENC PG §8.13: "setting maxNumRefFrames to a large value will
        // allow older frames to be available in the DPB even when some frames
        // have been invalidated, and allow for better picture quality as
        // compared to an intra frame."
        if (m_Config.enableLTR || m_Config.enableIntraRefresh)
        {
            h264.maxNumRefFrames = std::max(h264.maxNumRefFrames, (uint32_t)4);
        }

        // H.264 level: auto-select based on resolution and framerate. NVENC
        // enforces the level's MaxMBPS on reconfigure (a fixed 4.2 rejected
        // 1080p above ~64 fps with NV_ENC_ERR_INVALID_PARAM), so the level must
        // follow the live rate. The WebRTC transport keeps the signalled
        // level_idc constant (WebRTCServerSessionImpl CapH264SpsLevel).
        h264.level = NV_ENC_LEVEL_AUTOSELECT;

        // max_num_reorder_frames = 0 / max_dec_frame_buffering in the VUI, so a
        // decoder outputs each frame immediately instead of sizing its DPB from
        // the (transport-rewritten) level. Sunshine nvenc_base.cpp sets this too.
        h264.h264VUIParameters.bitstreamRestrictionFlag = 1;
        if (IsRgbInput())
        {
            DescribeSdrRgbInput(h264.h264VUIParameters);
        }

        // Store back
        m_H264Config = h264;

        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // DetermineFrameType — classify encoded frame from lock bitstream output
    //
    // AMD equivalent: GPUEncoderH264::DetermineFrameType reads
    //   AMF_VIDEO_ENCODER_OUTPUT_DATA_TYPE property from AMFBuffer
    // We read NV_ENC_LOCK_BITSTREAM::pictureType directly.
    // ─────────────────────────────────────────────────────────────────────────

    bool NvencH264Encoder::DetermineFrameType(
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
    // IsHDRSupported — H.264 is 8-bit only on most GPUs
    //
    // H.264 High 10 profile exists but is only supported on Blackwell+ GPUs.
    // For cloud gaming we target Pascal+ so HDR is not available for H.264.
    // ─────────────────────────────────────────────────────────────────────────

    bool NvencH264Encoder::IsHDRSupported() const noexcept
    {
        return false;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // EnableHDR — not supported for H.264
    // ─────────────────────────────────────────────────────────────────────────

    bool NvencH264Encoder::EnableHDR(bool /*enable*/)
    {
        // H.264 does not support HDR on target hardware (Pascal through Ada)
        return false;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // GetExtraData — retrieve SPS/PPS via NvEncGetSequenceParams
    //
    // AMD equivalent: GPUEncoderH264::GetExtraData reads
    //   AMF_VIDEO_ENCODER_EXTRADATA property from AMFComponent
    // We call nvEncGetSequenceParams directly on the NVENC session.
    // ─────────────────────────────────────────────────────────────────────────

    bool NvencH264Encoder::GetExtraData(std::vector<uint8_t>& extraData)
    {
        if (m_Encoder == nullptr)
        {
            return false;
        }

        // NV_ENC_SEQUENCE_PARAM_PAYLOAD for retrieving SPS/PPS
        NV_ENC_SEQUENCE_PARAM_PAYLOAD seqPayload = {};
        seqPayload.version = NV_ENC_SEQUENCE_PARAM_PAYLOAD_VER;

        // Allocate buffer for sequence params (SPS + PPS typically < 1KB)
        constexpr uint32_t kMaxSeqHdrLen = 1024;
        std::vector<uint8_t> spsppsBuffer(kMaxSeqHdrLen, 0);
        uint32_t outSize = 0;

        seqPayload.spsppsBuffer     = spsppsBuffer.data();
        seqPayload.inBufferSize     = kMaxSeqHdrLen;
        seqPayload.outSPSPPSPayloadSize = &outSize;

        NVENCSTATUS status = m_NvEncFn.nvEncGetSequenceParams(m_Encoder, &seqPayload);
        if (status != NV_ENC_SUCCESS)
        {
            return false;
        }

        extraData.assign(spsppsBuffer.begin(), spsppsBuffer.begin() + outSize);
        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // ToNvEncH264ProfileGUID — map H264Profile enum to NVENC GUID
    // ─────────────────────────────────────────────────────────────────────────

    GUID NvencH264Encoder::ToNvEncH264ProfileGUID(H264Profile profile)
    {
        switch (profile)
        {
        case H264Profile::BASELINE:
            return NV_ENC_H264_PROFILE_BASELINE_GUID;
        case H264Profile::MAIN:
            return NV_ENC_H264_PROFILE_MAIN_GUID;
        case H264Profile::HIGH:
            return NV_ENC_H264_PROFILE_HIGH_GUID;
        case H264Profile::HIGH_444:
            return NV_ENC_H264_PROFILE_HIGH_444_GUID;
        default:
            return NV_ENC_H264_PROFILE_MAIN_GUID;
        }
    }

} // namespace nsdk::video

// SPDX-License-Identifier: GPL-3.0-only
// Parts of this file come from Sunshine (https://github.com/LizardByte/Sunshine),
// Copyright (c) LizardByte and the Sunshine contributors, GPL-3.0-only.
// Changed for the Nimbuz streaming engine by NimbusPlay, 2025-2026.
// This notice goes before any other licence note in this file.

/*
 * NimbusStream SDK — Video Module Shared Definitions
 *
 * AMD reference: sdk/video/Defines.h
 * Namespace: nsdk::video (AMD: ssdk::video)
 *
 * Codec string constants, pipeline property keys, and video-specific
 * enumerations used across the entire video subsystem (capture, encode,
 * decode, transmit, receive, present).
 *
 * AMD → NimbusStream mapping:
 *   ssdk::video        → nsdk::video
 *   amf_pts            → nsdk::npts  (defined in transport-common/CodecDescriptor.h)
 *   L"ssdk::..."       → "nsdk::..." (narrow strings, no wchar_t dependency)
 *   AMF VCN codecs     → NVIDIA NVENC/NVDEC codecs (same codec IDs)
 *
 * GPU: NVIDIA (NvFBC + NVENC + NVDEC + CUDA)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // Codec string identifiers
    //
    // AMD: ssdk::video::CODEC_H264 = "avc", CODEC_HEVC = "hevc", CODEC_AV1 = "av1"
    // We keep the same strings for wire-protocol compatibility with transport layer.
    // ─────────────────────────────────────────────────────────────────────────

    extern const char* const CODEC_H264;    // "avc"
    extern const char* const CODEC_HEVC;    // "hevc"
    extern const char* const CODEC_AV1;     // "av1"

    // ─────────────────────────────────────────────────────────────────────────
    // Pipeline property keys
    //
    // AMD uses wchar_t (L"...") property keys for AMF property storage.
    // NimbusStream uses narrow char strings — our NBuffer::GetProperty/SetProperty
    // takes const char* keys. These are used to tag frames with metadata as they
    // flow through the capture → encode → transmit pipeline.
    // ─────────────────────────────────────────────────────────────────────────

    // Set on the first frame after a PTS discontinuity (e.g., stream restart)
    extern const char* const PROP_VIDEO_DISCONTINUITY;      // bool

    // Original capture timestamp before any pipeline processing
    extern const char* const PROP_ORIGIN_PTS;               // npts

    // Stream identifier for multi-stream scenarios
    extern const char* const PROP_STREAM_ID;                // int64_t

    // Timestamp when frame entered the client-side pipeline
    extern const char* const PROP_CLIENT_LATENCY_PTS;       // npts

    // Timestamp when frame entered the NVENC encoder
    extern const char* const PROP_ENCODER_IN_PTS;           // npts

    // Encoder processing time (encode exit - encode entry)
    extern const char* const PROP_ENCODER_LATENCY_PTS;      // npts

    // Timestamp when frame entered the video pipeline (capture output)
    extern const char* const PROP_VIDEO_IN_PTS;             // npts

    // ─────────────────────────────────────────────────────────────────────────
    // NVENC Codec GUIDs (from nvEncodeAPI.h)
    //
    // These are the NVIDIA-specific codec identifiers used when opening
    // an NVENC encode session. They map to the codec strings above.
    //
    // NV_ENC_CODEC_H264_GUID  → CODEC_H264 ("avc")
    // NV_ENC_CODEC_HEVC_GUID  → CODEC_HEVC ("hevc")
    // NV_ENC_CODEC_AV1_GUID   → CODEC_AV1  ("av1")
    // ─────────────────────────────────────────────────────────────────────────

    // ─────────────────────────────────────────────────────────────────────────
    // Encoder tuning presets for cloud gaming
    //
    // Maps to NVENC NV_ENC_TUNING_INFO enum values.
    // Cloud gaming uses ULTRA_LOW_LATENCY or LOW_LATENCY.
    // ─────────────────────────────────────────────────────────────────────────

    enum class EncoderTuning : int32_t
    {
        HIGH_QUALITY        = 1,    // NV_ENC_TUNING_INFO_HIGH_QUALITY
        LOW_LATENCY         = 2,    // NV_ENC_TUNING_INFO_LOW_LATENCY
        ULTRA_LOW_LATENCY   = 3,    // NV_ENC_TUNING_INFO_ULTRA_LOW_LATENCY
        LOSSLESS            = 4     // NV_ENC_TUNING_INFO_LOSSLESS
    };

    // ─────────────────────────────────────────────────────────────────────────
    // Encoder preset (performance vs quality tradeoff)
    //
    // Maps to NVENC NV_ENC_PRESET_P1_GUID through NV_ENC_PRESET_P7_GUID.
    // P1 = fastest (lowest quality), P7 = slowest (highest quality).
    // Cloud gaming typically uses P3-P4 for balanced latency/quality.
    // ─────────────────────────────────────────────────────────────────────────

    enum class EncoderPreset : int32_t
    {
        P1 = 1,     // Fastest — lowest quality
        P2 = 2,
        P3 = 3,     // Good balance for cloud gaming
        P4 = 4,     // Default for cloud gaming
        P5 = 5,
        P6 = 6,
        P7 = 7      // Slowest — highest quality
    };

    // ─────────────────────────────────────────────────────────────────────────
    // Rate control mode
    //
    // Maps to NVENC NV_ENC_PARAMS_RC_MODE.
    // Cloud gaming uses CBR for predictable bandwidth.
    // ─────────────────────────────────────────────────────────────────────────

    enum class RateControlMode : int32_t
    {
        CONSTQP     = 0,    // NV_ENC_PARAMS_RC_CONSTQP — constant QP
        VBR         = 1,    // NV_ENC_PARAMS_RC_VBR — variable bitrate
        CBR         = 2,    // NV_ENC_PARAMS_RC_CBR — constant bitrate (cloud gaming)
        TARGET_QUALITY = 3  // VBR + targetQuality (0-51 H264/HEVC, 0-63 AV1)
    };

    // ─────────────────────────────────────────────────────────────────────────
    // Multi-pass encoding mode
    //
    // Maps to NVENC NV_ENC_MULTI_PASS.
    // Cloud gaming evaluates quarter vs full resolution first pass.
    // ─────────────────────────────────────────────────────────────────────────

    enum class MultiPassMode : int32_t
    {
        DISABLED                = 0,    // NV_ENC_MULTI_PASS_DISABLED
        QUARTER_RESOLUTION      = 1,    // NV_ENC_TWO_PASS_QUARTER_RESOLUTION
        FULL_RESOLUTION         = 2     // NV_ENC_TWO_PASS_FULL_RESOLUTION
    };

    // ─────────────────────────────────────────────────────────────────────────
    // H.264 profile
    // ─────────────────────────────────────────────────────────────────────────

    enum class H264Profile : int32_t
    {
        BASELINE    = 66,
        MAIN        = 77,
        HIGH        = 100,
        HIGH_444    = 244
    };

    // ─────────────────────────────────────────────────────────────────────────
    // HEVC profile
    // ─────────────────────────────────────────────────────────────────────────

    enum class HEVCProfile : int32_t
    {
        MAIN        = 1,
        MAIN10      = 2,    // 10-bit HDR (Pascal+)
        MAIN_444    = 3
    };

    // ─────────────────────────────────────────────────────────────────────────
    // AV1 profile
    // ─────────────────────────────────────────────────────────────────────────

    enum class AV1Profile : int32_t
    {
        MAIN        = 0     // 8-bit or 10-bit (Ada Lovelace+)
    };

    // ─────────────────────────────────────────────────────────────────────────
    // NvFBC capture mode
    //
    // Determines how NvFBC delivers captured frames.
    // CUDA mode is preferred for zero-copy to NVENC.
    // ─────────────────────────────────────────────────────────────────────────

    enum class CaptureMode : int32_t
    {
        NVFBC_CUDA      = 0,    // Capture to CUdeviceptr (zero-copy to NVENC)
        NVFBC_GL        = 1,    // Capture to OpenGL texture
        NVFBC_HW_ENC    = 2,    // Capture directly to NVENC (lowest latency)
        NVFBC_SYS       = 3     // Capture to system memory (avoid — high latency)
    };

    // ─────────────────────────────────────────────────────────────────────────
    // Pixel format for encode input surfaces
    //
    // Maps to NVENC NV_ENC_BUFFER_FORMAT.
    // NV12 is the standard for H.264/HEVC 8-bit.
    // P010 (YUV420_10BIT) for HEVC Main10 / AV1 10-bit.
    // ─────────────────────────────────────────────────────────────────────────

    enum class PixelFormat : int32_t
    {
        NV12            = 0,    // NV_ENC_BUFFER_FORMAT_NV12 — 8-bit 4:2:0
        YV12            = 1,    // NV_ENC_BUFFER_FORMAT_YV12
        IYUV            = 2,    // NV_ENC_BUFFER_FORMAT_IYUV
        YUV444          = 3,    // NV_ENC_BUFFER_FORMAT_YUV444
        YUV420_10BIT    = 4,    // NV_ENC_BUFFER_FORMAT_YUV420_10BIT (P010)
        YUV444_10BIT    = 5,    // NV_ENC_BUFFER_FORMAT_YUV444_10BIT
        ARGB            = 6,    // NV_ENC_BUFFER_FORMAT_ARGB
        ARGB10          = 7,    // NV_ENC_BUFFER_FORMAT_ARGB10
        ABGR            = 8,    // NV_ENC_BUFFER_FORMAT_ABGR
        ABGR10          = 9     // NV_ENC_BUFFER_FORMAT_ABGR10
    };

    // ─────────────────────────────────────────────────────────────────────────
    // HDR metadata type
    // ─────────────────────────────────────────────────────────────────────────

    enum class HDRType : int32_t
    {
        NONE        = 0,
        HDR10       = 1,    // SMPTE ST.2086 mastering display + MaxCLL
        HLG         = 2     // Hybrid Log-Gamma
    };

    // ─────────────────────────────────────────────────────────────────────────
    // HDR mastering display metadata (SMPTE ST.2086)
    //
    // Injected into HEVC/AV1 bitstream via NVENC SEI/OBU.
    // Values in units of 0.00002 for primaries, 0.0001 for luminance.
    // ─────────────────────────────────────────────────────────────────────────

    struct HDRMasteringDisplay
    {
        // Display primaries (CIE 1931 xy chromaticity)
        uint16_t displayPrimariesX[3];  // R, G, B
        uint16_t displayPrimariesY[3];  // R, G, B
        uint16_t whitePointX;
        uint16_t whitePointY;

        // Luminance range (in units of 0.0001 cd/m²)
        uint32_t maxLuminance;          // e.g., 10000000 = 1000 nits
        uint32_t minLuminance;          // e.g., 50 = 0.005 nits
    };

    // ─────────────────────────────────────────────────────────────────────────
    // Content light level info (MaxCLL / MaxFALL)
    // ─────────────────────────────────────────────────────────────────────────

    struct HDRContentLightLevel
    {
        uint16_t maxContentLightLevel;      // MaxCLL in cd/m²
        uint16_t maxFrameAverageLightLevel; // MaxFALL in cd/m²
    };

    // ─────────────────────────────────────────────────────────────────────────
    // Color Parameters — AMD 1:1: ssdk::video::ColorParameters
    //
    // AMD stores transfer characteristic, color primaries, color profile,
    // and surface format for color space management in the encode pipeline.
    // Our NVIDIA equivalent uses the same structure but maps to NVENC
    // color space parameters (NV_ENC_CONFIG_H264::colorPrimaries, etc.)
    //
    // GAP 6 fix: Added to match AMD's ColorParameters class exactly.
    // ─────────────────────────────────────────────────────────────────────────

    enum class ColorTransferCharacteristic : int32_t
    {
        UNDEFINED   = 0,
        BT709       = 1,    // ITU-R BT.709 (SDR)
        BT2020_10   = 14,   // ITU-R BT.2020 10-bit
        BT2020_12   = 15,   // ITU-R BT.2020 12-bit
        SMPTE2084   = 16,   // SMPTE ST 2084 (PQ / HDR10)
        HLG         = 18    // ARIB STD-B67 (HLG)
    };

    enum class ColorPrimaries : int32_t
    {
        UNDEFINED   = 0,
        BT709       = 1,
        BT2020      = 9
    };

    enum class ColorProfile : int32_t
    {
        UNKNOWN     = 0,
        BT601       = 1,
        BT709       = 2,
        BT2020      = 3,
        JPEG        = 4     // Full range
    };

    class ColorParameters
    {
    public:
        ColorParameters() = default;

        inline ColorTransferCharacteristic GetXferCharacteristic() const noexcept { return m_XferChar; }
        inline void SetXferCharacteristic(ColorTransferCharacteristic val) noexcept { m_XferChar = val; }

        inline ColorPrimaries GetColorPrimaries() const noexcept { return m_ColorPrimaries; }
        inline void SetColorPrimaries(ColorPrimaries val) noexcept { m_ColorPrimaries = val; }

        inline ColorProfile GetColorProfile() const noexcept { return m_ColorProfile; }
        inline void SetColorProfile(ColorProfile val) noexcept { m_ColorProfile = val; }

        inline PixelFormat GetFormat() const noexcept { return m_Format; }
        inline void SetFormat(PixelFormat val) noexcept { m_Format = val; }

    private:
        ColorTransferCharacteristic m_XferChar      = ColorTransferCharacteristic::UNDEFINED;
        ColorPrimaries              m_ColorPrimaries = ColorPrimaries::UNDEFINED;
        ColorProfile                m_ColorProfile  = ColorProfile::UNKNOWN;
        PixelFormat                 m_Format        = PixelFormat::NV12;
    };

    // ─────────────────────────────────────────────────────────────────────────
    // Encoder configuration — aggregates all settings for an encode session
    //
    // This is the NimbusStream-specific config struct that maps to
    // NV_ENC_INITIALIZE_PARAMS + NV_ENC_CONFIG at the NVENC API level.
    // Used by VideoEncodeEngine and concrete encoder classes.
    // ─────────────────────────────────────────────────────────────────────────

    struct EncoderConfig
    {
        // Resolution
        uint32_t    width               = 1920;
        uint32_t    height              = 1080;
        // Max resolution for dynamic resolution change via NvEncReconfigureEncoder.
        // Per NVIDIA NVENC docs: H.264 max 4096x4096, HEVC/AV1 max 8192x8192.
        // Set at init time; cannot be changed via reconfigure.
        uint32_t    maxWidth            = 3840;     // 4K max — avoids VRAM waste on vGPU
        uint32_t    maxHeight           = 2160;

        // Frame rate (supports 30-360 fps; L40S: 360@1080p, 144@4K, 60@8K)
        uint32_t    frameRateNum        = 60;
        uint32_t    frameRateDen        = 1;

        // Codec
        const char* codec               = "avc";    // "avc", "hevc", "av1"

        // Quality — P4 for balanced quality/latency in cloud gaming streaming.
        // NVENC PG §3.4: P4 provides good quality with acceptable encode latency
        // on datacenter GPUs (L40S: <1ms at 1080p60). P1 sacrifices too much
        // quality for throughput gains that are unnecessary on dedicated GPUs.
        EncoderPreset   preset          = EncoderPreset::P4;
        EncoderTuning   tuning          = EncoderTuning::ULTRA_LOW_LATENCY;
        RateControlMode rateControl     = RateControlMode::CBR;
        // NVENC PG v13.0 §9 "Recommended NVENC Settings" lists
        // "Multi Pass – Quarter/Full (evaluate and decide)" for low-latency
        // game streaming, and its memory guidance in the same section states
        // that "Two pass rate control mode with first pass with full resolution
        // consumes more than first pass with quarter resolution." The decision
        // here is memory, not quality: an L40S-6Q profile has 6 GB total, and it
        // already carries the game's render target, the desktop-duplication
        // surface, the CUDA staging buffers and the NVENC reference-frame pool.
        // Quarter-resolution first pass keeps the motion-vector benefit of two
        // pass without the full-resolution scratch surfaces. Sunshine defaults
        // to quarter_resolution for the same reason
        // (.sunshine-ref/src/nvenc/nvenc_config.h: "quarter_resolution ... uses
        // less extra vram" vs "full_resolution ... uses more extra vram").
        MultiPassMode   multiPass       = MultiPassMode::QUARTER_RESOLUTION;

        // Bitrate (bits per second)
        uint32_t    averageBitRate      = 10000000; // 10 Mbps
        uint32_t    maxBitRate          = 10000000; // 10 Mbps — per SDK: maxBitRate = averageBitRate for CBR
        uint32_t    vbvBufferSize       = 0;        // 0 = auto-calculate ONE frame in VideoEncodeEngine::Init
        // A single frame — vbvBufferSize = averageBitRate / framerate — is what
        // NVENC PG v13.0 §9 "Recommended NVENC Settings" prescribes for
        // low-latency game streaming: "Very low VBV buffer size (e.g. single
        // frame = bitrate/framerate)". That immediacy IS the latency bound. The
        // VBV is the decoder's notional buffer, so its size is the delay the
        // encoder is permitted to build before a frame must be drainable; at one
        // frame the encoder must hit the per-frame budget every frame, so a
        // frame is sendable as soon as it is encoded and end-to-end latency
        // cannot exceed one frame of buffering.
        //
        // Do NOT enlarge this. A bigger VBV buys quality smoothing across scene
        // changes by letting individual frames overshoot the per-frame budget,
        // and on an interactive path that overshoot is paid twice: latency grows
        // with the buffer, and the burst has to cross a network that has no
        // headroom reserved for it. Sunshine's nvenc_vbv_increase defaults to 0,
        // i.e. single frame (.sunshine-ref/src/nvenc/nvenc_config.h:
        // vbv_percentage_increase = 0), and its own docs describe relaxing it as
        // something that "may also lead to packet loss if the network doesn't
        // have buffer headroom to handle bitrate spikes"
        // (.sunshine-ref/src_assets/.../locale/en.json: nvenc_vbv_increase_desc).

        // ── CBR filler-data insertion ────────────────────────────────────────
        // nvEncodeAPI.h, NV_ENC_CONFIG_H264::enableFillerDataInsertion (and the
        // identical HEVC/AV1 fields): "Set to 1 to enable insertion of filler
        // data in the bitstream. This flag will take effect only when one of the
        // CBR rate control modes ... is in use and both frameRateNum and
        // frameRateDen are set to non-zero values."
        //
        // Filler pads EVERY access unit up to the per-frame bitrate budget, so
        // the encoder emits the full CBR target regardless of scene complexity.
        // That is correct for a constant-rate broadcast contribution feed, and
        // WRONG for WebRTC: the padding is real RTP payload that consumes real
        // path bandwidth, and it defeats congestion control because egress
        // cannot fall below the target even on a completely static desktop.
        //
        // Measured on golden-windows-build: with filler enabled every logged
        // access unit was exactly 52083 bytes == 25000000 / 60 / 8, i.e. a hard
        // 25 Mbps floor. The send path could not absorb it, the post-payloader
        // queue backed up to 4.2 MB / 3557 packets, and the client rendered
        // nothing because everything that arrived was past its jitter deadline.
        //
        // Default OFF. Interactive streaming wants content-adaptive rate.
        bool        enableFillerData    = false;

        // ── Quality bounds (QP) — NVIDIA VIOS webrtc_video_quality_tunning derived ──
        // When enableQPRange is true, the encoder clamps quantization to these
        // bounds. Each encoder further clamps to its codec's valid range
        // (H.264/HEVC: 0–51, AV1: 0–63). Separate I/P ranges mirror the NVIDIA
        // VIOS qp_range_I / qp_range_P tables (see VideoQualityTuning.h for the
        // per-resolution values these are populated from). Lower QP = higher
        // quality (more bits); a tighter I-frame max preserves keyframe fidelity
        // while allowing P-frames to stretch under congestion.
        //
        // The MAX bounds must stay at the codec ceiling for an interactive CBR
        // profile. Per nvEncodeAPI.h, NV_ENC_RC_PARAMS::maxQP "Specifies the
        // maximum QP used for rate control" and applies only when
        // NV_ENC_CONFIG::enableMaxQP is 1 — which this code sets whenever
        // enableQPRange is true. A cap below the codec ceiling therefore
        // OVERRIDES rate control: an IDR that would need QP 40 to fit the VBV
        // is emitted at the capped QP instead and overshoots the budget by
        // several times. The VIOS ladder's I-frame cap of 30 is tuned for a
        // quality-floor surveillance profile, not for a congestion-controlled
        // WebRTC path, so it is not the right default here.
        bool        enableQPRange       = true;
        uint32_t    qpMinI              = 0;        // I-frame min QP (best-quality bound)
        uint32_t    qpMaxI              = 51;       // I-frame max QP — codec ceiling: never override RC
        uint32_t    qpMinP              = 0;        // P-frame min QP
        uint32_t    qpMaxP              = 51;       // P-frame max QP — codec ceiling

        // ── Keyframe / DRC cadence — NVIDIA VIOS webrtc_out_* derived ──
        // iFrameInterval   : periodic I-frame cadence in frames (VIOS
        //                    webrtc_out_set_iframe_interval = 30)
        // idrInterval      : IDR cadence in frames (VIOS
        //                    webrtc_out_set_idr_interval = 256)
        // minDrcIntervalSec: minimum seconds between dynamic-rate-control (bitrate)
        //                    changes (VIOS webrtc_out_min_drc_interval = 5). Consumed
        //                    by ABREngine to throttle reconfigure requests.
        // insertSpsPps     : repeat SPS/PPS/VPS with every IDR (VIOS
        //                    webrtc_out_enable_insert_sps_pps = TRUE). Already the
        //                    encoder default; exposed here for explicit control.
        //
        // NOTE: For interactive cloud gaming the default low-latency path uses an
        // INFINITE GOP (gopLength = NVENC_INFINITE_GOPLENGTH) with PLI/forceIDR
        // recovery, which avoids periodic-IDR bitrate spikes on constrained links.
        // The VIOS periodic cadence (surveillance-tuned) is applied ONLY when
        // useVIOSKeyframeCadence is explicitly enabled.
        bool        useVIOSKeyframeCadence = false;
        uint32_t    iFrameInterval      = 30;
        uint32_t    idrInterval         = 256;
        uint32_t    minDrcIntervalSec   = 5;
        bool        insertSpsPps        = true;

        // GOP — per NVIDIA AppEncLowLatency sample: INFINITE GOP for streaming.
        // Periodic IDR frames cause bitrate spikes that break low-bandwidth
        // connections. Error recovery uses WebRTC PLI/FIR → forceIDR instead.
        uint32_t    gopLength           = 0xFFFFFFFF; // NVENC_INFINITE_GOPLENGTH
        uint32_t    bFrames             = 0;          // No B-frames for low latency

        // Adaptive quantization
        bool        enableSpatialAQ     = true;
        uint32_t    aqStrength          = 0;        // 0 = auto, 1-15 manual
        bool        enableTemporalAQ    = false;    // Disabled on vGPU: uses extra CUDA VRAM

        // Error resilience — per NVIDIA NVENC PG v13.0 §8.13:
        //
        // 1. Intra Refresh: "When using infinite GOP length, no intra frames
        //    are transmitted and intra refresh may be a useful mechanism for
        //    recovery from transmission errors."
        //    Gradually replaces macroblocks with intra-coded ones over
        //    intraRefreshCnt frames, every intraRefreshPeriod frames.
        //    This is the PRIMARY error recovery for infinite GOP streaming.
        //
        // 2. Reference Picture Invalidation (NvEncInvalidateRefFrames):
        //    "When a picture decoded by a client is found to be corrupt,
        //    the client can prevent further corruption by asking the encoder
        //    to invalidate this frame." Requires out-of-band upstream channel
        //    (our DataChannel provides this).
        //
        // 3. Long-Term Reference (LTR): Mark specific frames as long-term
        //    references that persist in the DPB. Used with invalidation for
        //    faster recovery — the encoder can fall back to an LTR frame
        //    instead of encoding a full intra frame.
        //
        // NOTE: NVIDIA does NOT use PLI/FIR for error recovery. Those are
        // WebRTC/RTCP mechanisms from Google's libwebrtc. Per NVIDIA Jetson
        // forum (forums.developer.nvidia.com/t/319543): "the orin hardware
        // encoder does not react when Chrome sends NACK via webrtc to force
        // sending back key unit events." NVIDIA uses NvEncInvalidateRefFrames
        // + Intra Refresh instead.
        // Intra Refresh DEFAULT OFF — 1:1 with Sunshine (.sunshine-ref/src/nvenc/
        // nvenc_base.cpp), the proven production browser-streaming reference, which
        // enables intra refresh ONLY when the client explicitly requests it
        // (client_config.enableIntraRefresh==1) and, when it does, ALSO sets
        // outputRecoveryPointSEI=1 so a decoder can start mid-stream.
        //
        // ROOT CAUSE (browser fps=0): with intra refresh ON + infinite GOP, NVENC
        // emits exactly ONE IDR at stream start and thereafter recovers via rolling
        // intra-refresh waves, which are P-frames carrying intra slices
        // (NV_ENC_PIC_TYPE_P) — NOT IDR frames (NVENC PG v11/v13 §8.12). A WebRTC
        // (Chrome) decoder that joins AFTER that first IDR — or any later-connecting
        // client — never receives a decodable keyframe and stays at 0 fps/black,
        // and NV_ENC_PIC_FLAG_FORCEIDR for the new session is serviced as a refresh
        // wave instead of a true IDR. We have an upstream feedback channel (PLI over
        // RTCP) AND NACK/RTX retransmission (do-nack=TRUE), so per NVENC PG §8.12
        // intra refresh (the "no feedback channel" mechanism) is the wrong tool here.
        // Disabling it makes FORCEIDR emit real IDRs on connect + on PLI, exactly
        // like Sunshine serving Moonlight/browser clients.
        bool        enableIntraRefresh  = false;    // OFF by default (Sunshine 1:1) — FORCEIDR emits real IDRs
        uint32_t    intraRefreshPeriod  = 60;       // (only used if explicitly re-enabled)
        uint32_t    intraRefreshCnt     = 5;        // (only used if explicitly re-enabled)
        bool        enableLTR           = true;     // Long-term reference for invalidation fallback
        uint32_t    maxLTRFrames        = 2;

        // Input format
        PixelFormat inputFormat         = PixelFormat::NV12;

        // Color space — AMD 1:1: ColorParameters passed to encoder Init()
        // GAP 6: tracks transfer characteristic, primaries, profile for
        // correct VUI/SEI injection in H.264/HEVC/AV1 bitstream headers.
        ColorParameters inputColorParams;

        // HDR
        HDRType     hdrType             = HDRType::NONE;
        uint32_t    bitDepth            = 8;        // 8 or 10

        // Output
        bool        enableOutputInVidmem = false;   // System memory on vGPU to save VRAM

        // Zero-copy input (Phase 1 — capture→encode copy elimination)
        // When true, VideoEncodeEngine registers the CALLER's CUDA buffer
        // (e.g. AVStreamer's m_OwnedCudaBuffer) directly with NVENC and encodes
        // from it in place, skipping the internal cuMemcpy2D into a private
        // input buffer. This removes one full-frame device→device copy per frame.
        // Default OFF — preserves the pre-allocated-copy path byte-for-byte.
        // Can also be enabled at runtime via env NIMBUS_ZEROCOPY_INPUT=1.
        // Inspired by the zero-copy GPU-streaming patents (US8,984,167 et al.),
        // implemented with the standard NvEncRegisterResource API — not cloned.
        bool        zeroCopyInput       = false;

        // Reuse output bitstream buffers (Phase 1 — per-frame heap-alloc elimination)
        // When true, MonoscopicVideoOutput keeps ONE persistent, capacity-retaining
        // host bitstream vector + ONE persistent NBuffer and recycles them every
        // frame instead of allocating a fresh std::vector + make_shared<vector> +
        // make_shared<NBuffer> on each encoded frame. This is safe because the
        // WebRTC session copies the NALUs into its own GstBuffer synchronously
        // inside SendVideoFrame (gst_buffer_new_allocate + gst_buffer_fill), so the
        // SDK no longer references our buffer once SendVideoFrame returns, and the
        // retrieve→send path runs sequentially on the single capture thread.
        // Default OFF — preserves the per-frame allocation path byte-for-byte.
        // Can also be enabled at runtime via env NIMBUS_PREALLOC_BITSTREAM=1.
        // This is the NVIDIA NvEncoderCuda pre-allocated host-buffer reuse pattern
        // (NVENC PG v13.0 §10 buffer strategy) applied to the output side.
        bool        reuseOutputBuffers  = false;

        // Threading
        bool        enableAsyncMode     = false;    // Sync mode on Linux (only mode)
    };

    // ─────────────────────────────────────────────────────────────────────────
    // Decoder configuration
    // ─────────────────────────────────────────────────────────────────────────

    struct DecoderConfig
    {
        const char* codec               = "avc";
        uint32_t    width               = 1920;
        uint32_t    height              = 1080;
        uint32_t    bitDepth            = 8;
        uint32_t    maxWidth            = 3840;
        uint32_t    maxHeight           = 2160;
        bool        enableDeinterlace   = false;
        PixelFormat outputFormat        = PixelFormat::NV12;
    };

} // namespace nsdk::video

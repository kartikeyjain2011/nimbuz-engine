/*
 * NimbusStream SDK — Per-Resolution Video Quality Tuning
 *
 * Encapsulates the proven per-resolution bitrate + QP tuning ladder derived
 * from NVIDIA's VIOS (Video IO & Storage) microservice
 * `webrtc_video_quality_tunning` configuration, and the VIOS `webrtc_out_*`
 * keyframe / dynamic-rate-control (DRC) cadence.
 *
 * Source (NVIDIA VSS 3.x VIOS Config, webrtc_video_quality_tunning):
 *   2160p: bitrate_start 20000, range [15000,25000] kbps, QP_I [0,30],  QP_P [0,51]
 *   1440p: bitrate_start 10000, range [ 8000,15000] kbps, QP_I [10,30], QP_P [10,30]
 *   1080p: bitrate_start  5000, range [ 3000, 8000] kbps, QP_I [10,30], QP_P [10,30]
 *    720p: bitrate_start  3000, range [ 2000, 5000] kbps
 *    480p: bitrate_start  1000, range [  800, 3000] kbps
 *
 * VIOS webrtc_out_* cadence:
 *   webrtc_out_set_iframe_interval = 30
 *   webrtc_out_set_idr_interval    = 256
 *   webrtc_out_min_drc_interval    = 5   (seconds)
 *   webrtc_out_enable_insert_sps_pps = TRUE
 *
 * These are surveillance-domain values from NVIDIA; we adopt the bitrate/QP
 * curves (they are resolution-relative and codec-agnostic) and expose the
 * cadence values, but the interactive cloud-gaming default keeps an INFINITE
 * GOP with PLI/forceIDR recovery (see EncoderConfig::useVIOSKeyframeCadence).
 *
 * Namespace: nsdk::video
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "Defines.h"
#include "ABREngine.h"

#include <cstdint>
#include <vector>

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // QualityTier — one row of the VIOS-derived per-resolution ladder.
    //
    // All bitrates are stored in bits-per-second (VIOS config is kbps; converted
    // on ingest). QP bounds are on the H.264/HEVC 0–51 scale; AV1 encoders scale
    // to their 0–63 range when applied.
    // ─────────────────────────────────────────────────────────────────────────
    struct QualityTier
    {
        uint32_t    height;             // Ladder key: vertical resolution (2160,1440,1080,720,480)
        uint32_t    width;              // 16:9 companion width (3840,2560,1920,1280,854)
        uint32_t    bitrateStartBps;    // Initial target bitrate
        uint32_t    bitrateMinBps;      // ABR floor for this tier
        uint32_t    bitrateMaxBps;      // ABR ceiling for this tier
        uint32_t    qpMinI;             // I-frame min QP (best-quality bound)
        uint32_t    qpMaxI;             // I-frame max QP (worst-quality bound)
        uint32_t    qpMinP;             // P-frame min QP
        uint32_t    qpMaxP;             // P-frame max QP
        const char* label;             // Human-readable tier name ("2160p", …)
    };

    // ─────────────────────────────────────────────────────────────────────────
    // VIOS keyframe / DRC cadence constants (webrtc_out_*).
    // ─────────────────────────────────────────────────────────────────────────
    namespace vios_cadence
    {
        constexpr uint32_t kIFrameInterval   = 30;   // frames
        constexpr uint32_t kIdrInterval      = 256;  // frames
        constexpr uint32_t kMinDrcIntervalSec = 5;   // seconds between DRC (bitrate) changes
        constexpr bool     kInsertSpsPps     = true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // VideoQualityTuning — static accessors over the VIOS-derived ladder.
    // ─────────────────────────────────────────────────────────────────────────
    class VideoQualityTuning
    {
    public:
        /// Full VIOS-derived ladder, ordered high → low resolution.
        static const std::vector<QualityTier>& Ladder();

        /// Select the tier whose height best matches the requested height.
        /// Chooses the closest tier by absolute height difference; ties resolve
        /// to the higher-resolution tier. Never returns nullptr — always yields
        /// a valid tier (clamps to the ladder extremes for out-of-range inputs).
        static const QualityTier& TierForResolution(uint32_t width, uint32_t height);

        /// Populate the bitrate + QP fields of an EncoderConfig from a tier.
        /// Leaves resolution/fps/codec untouched (caller owns those). Sets
        /// averageBitRate/maxBitRate to the tier start bitrate, computes a
        /// single-frame VBV buffer (NVENC PG v13.0 §9 low-latency game
        /// streaming: bitrate/framerate), and enables the QP range. Also
        /// propagates the VIOS DRC interval into minDrcIntervalSec.
        static void ApplyTier(EncoderConfig& cfg, const QualityTier& tier, uint32_t fps = 60);

        /// Convenience: resolve the tier for cfg.width/cfg.height and apply it.
        static void ApplyForConfig(EncoderConfig& cfg);

        /// Build a provisioned ABR profile ladder (Red5/Ant-Media style) from the
        /// VIOS tiers for use with ABREngine::SetProfiles(). Profiles are returned
        /// ascending by bitrate (as ABREngine requires). minBandwidthBps is set to
        /// each tier's bitrateMinBps so SelectOptimalProfile picks the richest tier
        /// the link can sustain. The ladder is optionally capped to maxHeight so a
        /// 1080p session never advertises a 4K profile.
        static std::vector<ABREngine::Profile> BuildABRProfileLadder(uint32_t fps = 60,
                                                                      uint32_t maxHeight = 2160);
    };

} // namespace nsdk::video

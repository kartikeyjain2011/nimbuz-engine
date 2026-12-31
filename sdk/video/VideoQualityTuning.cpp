/*
 * NimbusStream SDK — Per-Resolution Video Quality Tuning (Implementation)
 *
 * See VideoQualityTuning.h for the derivation and source (NVIDIA VIOS
 * webrtc_video_quality_tunning + webrtc_out_* cadence).
 *
 * Namespace: nsdk::video
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "VideoQualityTuning.h"

#include <algorithm>
#include <cstdlib>

namespace nsdk::video
{
    namespace
    {
        // kbps → bps helper (VIOS config expresses bitrates in kbps).
        constexpr uint32_t Kbps(uint32_t kbps) { return kbps * 1000u; }

        // The VIOS-derived ladder — values are 1:1 with the NVIDIA VIOS
        // webrtc_video_quality_tunning config object, except the 2160p rung,
        // which follows the session bitrate policy that funds 2160p H.264 at
        // 45 Mbps rather than VIOS's 20 Mbps 1080p-class allocation:
        //   resolution_2160 {bitrate_start:20000, range:[15000,25000], qp_I:[0,30],  qp_P:[0,51]}
        //   resolution_1440 {bitrate_start:10000, range:[ 8000,15000], qp_I:[10,30], qp_P:[10,30]}
        //   resolution_1080 {bitrate_start: 5000, range:[ 3000, 8000], qp_I:[10,30], qp_P:[10,30]}
        //   resolution_720  {bitrate_start: 3000, range:[ 2000, 5000], qp_I:[10,30], qp_P:[10,30]}
        //   resolution_480  {bitrate_start: 1000, range:[  800, 3000], qp_I:[10,30], qp_P:[10,30]}
        const std::vector<QualityTier> kLadder = {
            // height  width  start          min             max            qpI     qpP    label
            { 2160,    3840,  Kbps(45000),   Kbps(25000),    Kbps(50000),   0, 30,  0, 51,  "2160p" },
            { 1440,    2560,  Kbps(10000),   Kbps(8000),     Kbps(15000),  10, 30, 10, 30,  "1440p" },
            { 1080,    1920,  Kbps(5000),    Kbps(3000),     Kbps(8000),   10, 30, 10, 30,  "1080p" },
            {  720,    1280,  Kbps(3000),    Kbps(2000),     Kbps(5000),   10, 30, 10, 30,  "720p"  },
            {  480,     854,  Kbps(1000),    Kbps(800),      Kbps(3000),   10, 30, 10, 30,  "480p"  },
        };
    } // namespace

    const std::vector<QualityTier>& VideoQualityTuning::Ladder()
    {
        return kLadder;
    }

    const QualityTier& VideoQualityTuning::TierForResolution(uint32_t /*width*/, uint32_t height)
    {
        // Closest-by-height selection. Ladder is ordered high → low; on an exact
        // tie in distance we keep the earlier (higher-resolution) tier because we
        // only replace 'best' on a strictly smaller difference.
        const QualityTier* best = &kLadder.front();
        uint32_t bestDiff = (height > best->height) ? (height - best->height)
                                                     : (best->height - height);

        for (const auto& tier : kLadder)
        {
            uint32_t diff = (height > tier.height) ? (height - tier.height)
                                                   : (tier.height - height);
            if (diff < bestDiff)
            {
                bestDiff = diff;
                best = &tier;
            }
        }
        return *best;
    }

    void VideoQualityTuning::ApplyTier(EncoderConfig& cfg, const QualityTier& tier, uint32_t fps)
    {
        if (fps == 0) fps = 60;

        // Bitrate: start at the tier's initial target. For CBR cloud gaming
        // maxBitRate == averageBitRate (SDK convention documented in Defines.h).
        cfg.averageBitRate = tier.bitrateStartBps;
        cfg.maxBitRate     = tier.bitrateStartBps;

        // VBV buffer = one frame of bits. NVIDIA Video Codec SDK 13.0
        // Programming Guide §9 prescribes a very low VBV buffer size (single
        // frame = bitrate/framerate) for low-latency game streaming: that
        // immediacy is what bounds latency to a single frame. Enlarging it
        // buys quality smoothing at the cost of bitrate overshoot and packet
        // loss on a constrained path. Matches VideoEncodeEngine::Init().
        cfg.vbvBufferSize  = tier.bitrateStartBps / fps;

        // Quality bounds (QP). Stored on the 0–51 scale; per-codec encoders
        // clamp to their valid ceiling (H.264/HEVC 51, AV1 63).
        cfg.enableQPRange  = true;
        cfg.qpMinI         = tier.qpMinI;
        cfg.qpMaxI         = tier.qpMaxI;
        cfg.qpMinP         = tier.qpMinP;
        cfg.qpMaxP         = tier.qpMaxP;

        // Propagate VIOS DRC throttle (min seconds between bitrate changes).
        cfg.minDrcIntervalSec = vios_cadence::kMinDrcIntervalSec;
        cfg.insertSpsPps      = vios_cadence::kInsertSpsPps;
    }

    void VideoQualityTuning::ApplyForConfig(EncoderConfig& cfg)
    {
        const QualityTier& tier = TierForResolution(cfg.width, cfg.height);
        const uint32_t fps = (cfg.frameRateDen > 0) ? (cfg.frameRateNum / cfg.frameRateDen) : 60u;
        ApplyTier(cfg, tier, fps);
    }

    std::vector<ABREngine::Profile> VideoQualityTuning::BuildABRProfileLadder(uint32_t fps,
                                                                              uint32_t maxHeight)
    {
        if (fps == 0) fps = 60;

        std::vector<ABREngine::Profile> profiles;
        profiles.reserve(kLadder.size());

        for (const auto& tier : kLadder)
        {
            if (tier.height > maxHeight)
                continue; // don't advertise a resolution above the session cap

            ABREngine::Profile p;
            p.bitrateBps      = tier.bitrateStartBps;
            p.width           = tier.width;
            p.height          = tier.height;
            p.fps             = fps;
            p.label           = tier.label;
            // Require the tier's floor bandwidth before selecting it, so the
            // engine only climbs to a tier the link can actually sustain.
            p.minBandwidthBps = tier.bitrateMinBps;
            profiles.push_back(p);
        }

        // ABREngine::SetProfiles requires ascending-by-bitrate ordering; the
        // ladder is high→low, so reverse into low→high.
        std::reverse(profiles.begin(), profiles.end());
        return profiles;
    }

} // namespace nsdk::video

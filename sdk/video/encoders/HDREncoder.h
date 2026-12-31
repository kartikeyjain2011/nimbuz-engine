/*
 * NimbusStream SDK — HDR Metadata Utility
 *
 * AMD reference: sdk/video/encoders/HDREncoder.h
 * Namespace: nsdk::video (AMD: ssdk::video)
 *
 * Utility class for injecting HDR10 metadata into NVENC encode sessions.
 * Not an encoder itself — used by NvencHEVCEncoder and NvencAV1Encoder
 * to configure mastering display color volume SEI and content light level SEI.
 *
 * AMD → NimbusStream mapping:
 *   ssdk::video::HDREncoder  → nsdk::video::HDREncoder (utility, not base class)
 *   AMF_VIDEO_COLOR_HDR_METADATA → NV_ENC_CONFIG SEI metadata flags
 *   AMF SubmitInput HDR path → ApplyToEncodeConfig() at init/reconfig time
 *
 * GPU: NVIDIA (NVENC via nvEncodeAPI.h)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "../Defines.h"

#include <nvEncodeAPI.h>
#include <vector>
#include <cstdint>

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // HDREncoder — HDR10 metadata injection utility
    //
    // AMD equivalent: ssdk::video::HDREncoder (abstract base class)
    //   - AMD's HDREncoder inherits VideoEncodeEngine and overrides SubmitInput
    //     to extract HDR metadata from AMFSurface properties per-frame
    //   - Our HDREncoder is a standalone utility that configures NV_ENC_CONFIG
    //     with mastering display and content light level SEI metadata
    //
    // Usage:
    //   HDREncoder hdr;
    //   hdr.SetMasteringDisplay(masteringInfo);
    //   hdr.SetContentLightLevel(cllInfo);
    //   hdr.ApplyToEncodeConfig(encodeConfig);  // Before NvEncInitializeEncoder
    // ─────────────────────────────────────────────────────────────────────────

    class HDREncoder
    {
    public:
        HDREncoder() = default;
        ~HDREncoder() = default;

        /// Set SMPTE ST.2086 mastering display color volume metadata.
        void SetMasteringDisplay(const HDRMasteringDisplay& mastering);

        /// Set content light level info (MaxCLL / MaxFALL).
        void SetContentLightLevel(const HDRContentLightLevel& cll);

        /// Apply HDR color space signaling (VUI) to NV_ENC_CONFIG.
        /// Sets BT.2020 + PQ transfer in hevcVUIParameters.
        /// Note: In SDK 12.0, mastering display and CLL metadata must be
        /// injected per-frame as SEI payloads (see Build*SEI methods).
        /// Call before NvEncInitializeEncoder or NvEncReconfigureEncoder.
        bool ApplyToEncodeConfig(NV_ENC_CONFIG& config) const;

        /// Build mastering display colour volume SEI payload (type 137).
        /// Returns 24-byte payload for NV_ENC_PIC_PARAMS_HEVC::seiPayloadArray.
        std::vector<uint8_t> BuildMasteringDisplaySEI() const;

        /// Build content light level info SEI payload (type 144).
        /// Returns 4-byte payload for NV_ENC_PIC_PARAMS_HEVC::seiPayloadArray.
        std::vector<uint8_t> BuildContentLightLevelSEI() const;

        /// Whether mastering display metadata has been set.
        inline bool HasMasteringDisplay() const noexcept { return m_HasMastering; }

        /// Whether content light level metadata has been set.
        inline bool HasContentLightLevel() const noexcept { return m_HasCLL; }

    private:
        HDREncoder(const HDREncoder&) = delete;
        HDREncoder& operator=(const HDREncoder&) = delete;

        HDRMasteringDisplay     m_Mastering     = {};
        HDRContentLightLevel    m_CLL           = {};
        bool                    m_HasMastering  = false;
        bool                    m_HasCLL        = false;
    };

} // namespace nsdk::video

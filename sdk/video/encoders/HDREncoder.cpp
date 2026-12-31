/*
 * NimbusStream SDK — HDR Metadata Utility Implementation
 *
 * AMD reference: sdk/video/encoders/HDREncoder.cpp
 * Namespace: nsdk::video
 *
 * Implements HDR10 metadata injection for NVENC Video Codec SDK 12.0.
 *
 * SDK 12.0 API for HDR:
 *   - VUI parameters (colourPrimaries, transferCharacteristics, matrixCoefficients)
 *     are set in NV_ENC_CONFIG_HEVC::hevcVUIParameters at init time.
 *   - Mastering display color volume SEI (type 137) and content light level SEI
 *     (type 144) are injected per-frame via NV_ENC_PIC_PARAMS_HEVC::seiPayloadArray.
 *   - SDK 13.0 added outputMasteringDisplay/outputMaxCll/pMasteringDisplay/pMaxCll
 *     convenience fields, but those do NOT exist in SDK 12.0.
 *
 * Reference: NVIDIA Video Codec SDK 12.0 Programming Guide, Section 8.5 (High Bit Depth)
 *            and nvEncodeAPI.h v12.0.16 struct definitions.
 *
 * GPU: NVIDIA (NVENC via nvEncodeAPI.h)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "HDREncoder.h"

#include <cstring>
#include <vector>

namespace nsdk::video
{
    void HDREncoder::SetMasteringDisplay(const HDRMasteringDisplay& mastering)
    {
        m_Mastering = mastering;
        m_HasMastering = true;
    }

    void HDREncoder::SetContentLightLevel(const HDRContentLightLevel& cll)
    {
        m_CLL = cll;
        m_HasCLL = true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // ApplyToEncodeConfig — configure VUI for HDR10 color space signaling
    //
    // SDK 12.0: NV_ENC_CONFIG_HEVC has hevcVUIParameters with:
    //   - colourDescriptionPresentFlag (uint32_t)
    //   - colourPrimaries (NV_ENC_VUI_COLOR_PRIMARIES enum)
    //   - transferCharacteristics (NV_ENC_VUI_TRANSFER_CHARACTERISTIC enum)
    //   - matrixCoefficients (NV_ENC_VUI_MATRIX_COEFFS enum)
    //   - videoFullRangeFlag (uint32_t)
    //
    // Mastering display and CLL are NOT in NV_ENC_CONFIG_HEVC in SDK 12.0.
    // They must be injected per-frame as custom SEI payloads via
    // NV_ENC_PIC_PARAMS_HEVC::seiPayloadArray (see ApplyPerFrameSEI).
    // ─────────────────────────────────────────────────────────────────────────

    bool HDREncoder::ApplyToEncodeConfig(NV_ENC_CONFIG& config) const
    {
        if (!m_HasMastering && !m_HasCLL)
        {
            return false;
        }

        // Configure HEVC VUI for BT.2020 + PQ (HDR10 color space)
        NV_ENC_CONFIG_HEVC& hevc = config.encodeCodecConfig.hevcConfig;
        NV_ENC_CONFIG_HEVC_VUI_PARAMETERS& vui = hevc.hevcVUIParameters;

        // Signal HDR10 color volume in VUI parameters
        vui.colourDescriptionPresentFlag = 1;
        vui.colourPrimaries              = NV_ENC_VUI_COLOR_PRIMARIES_BT2020;           // 9
        vui.transferCharacteristics      = NV_ENC_VUI_TRANSFER_CHARACTERISTIC_SMPTE2084; // 16 (PQ)
        vui.colourMatrix                 = NV_ENC_VUI_MATRIX_COEFFS_BT2020_NCL;         // 9
        vui.videoFullRangeFlag           = 0;  // Limited range for HDR10

        // Note: In SDK 12.0, mastering display and CLL metadata must be
        // injected per-frame as SEI payloads. Call BuildMasteringDisplaySEI()
        // and BuildContentLightLevelSEI() to get the payloads, then set them
        // in NV_ENC_PIC_PARAMS_HEVC::seiPayloadArray before each encode call.

        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // BuildMasteringDisplaySEI — construct SEI payload type 137
    //
    // HEVC SEI mastering_display_colour_volume (payload type 137)
    // Format per ITU-T H.265 D.2.28:
    //   for (c = 0; c < 3; c++) {
    //     display_primaries_x[c]  (16 bits)
    //     display_primaries_y[c]  (16 bits)
    //   }
    //   white_point_x             (16 bits)
    //   white_point_y             (16 bits)
    //   max_display_mastering_luminance (32 bits)
    //   min_display_mastering_luminance (32 bits)
    //
    // Total: 24 bytes
    // ─────────────────────────────────────────────────────────────────────────

    std::vector<uint8_t> HDREncoder::BuildMasteringDisplaySEI() const
    {
        std::vector<uint8_t> payload(24);
        uint8_t* p = payload.data();

        // Display primaries (3 pairs of uint16_t, big-endian). H.265 D.3.28
        // suggests the order green, blue, red; the struct stores R, G, B.
        for (const int c : {1, 2, 0})
        {
            uint16_t x = m_Mastering.displayPrimariesX[c];
            uint16_t y = m_Mastering.displayPrimariesY[c];
            *p++ = static_cast<uint8_t>(x >> 8);
            *p++ = static_cast<uint8_t>(x & 0xFF);
            *p++ = static_cast<uint8_t>(y >> 8);
            *p++ = static_cast<uint8_t>(y & 0xFF);
        }

        // White point (uint16_t, big-endian)
        *p++ = static_cast<uint8_t>(m_Mastering.whitePointX >> 8);
        *p++ = static_cast<uint8_t>(m_Mastering.whitePointX & 0xFF);
        *p++ = static_cast<uint8_t>(m_Mastering.whitePointY >> 8);
        *p++ = static_cast<uint8_t>(m_Mastering.whitePointY & 0xFF);

        // Max luminance (uint32_t, big-endian)
        uint32_t maxL = m_Mastering.maxLuminance;
        *p++ = static_cast<uint8_t>(maxL >> 24);
        *p++ = static_cast<uint8_t>((maxL >> 16) & 0xFF);
        *p++ = static_cast<uint8_t>((maxL >> 8) & 0xFF);
        *p++ = static_cast<uint8_t>(maxL & 0xFF);

        // Min luminance (uint32_t, big-endian)
        uint32_t minL = m_Mastering.minLuminance;
        *p++ = static_cast<uint8_t>(minL >> 24);
        *p++ = static_cast<uint8_t>((minL >> 16) & 0xFF);
        *p++ = static_cast<uint8_t>((minL >> 8) & 0xFF);
        *p++ = static_cast<uint8_t>(minL & 0xFF);

        return payload;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // BuildContentLightLevelSEI — construct SEI payload type 144
    //
    // HEVC SEI content_light_level_info (payload type 144)
    // Format per ITU-T H.265 D.2.31:
    //   max_content_light_level          (16 bits)
    //   max_pic_average_light_level      (16 bits)
    //
    // Total: 4 bytes
    // ─────────────────────────────────────────────────────────────────────────

    std::vector<uint8_t> HDREncoder::BuildContentLightLevelSEI() const
    {
        std::vector<uint8_t> payload(4);
        uint8_t* p = payload.data();

        uint16_t maxCLL  = m_CLL.maxContentLightLevel;
        uint16_t maxFALL = m_CLL.maxFrameAverageLightLevel;

        *p++ = static_cast<uint8_t>(maxCLL >> 8);
        *p++ = static_cast<uint8_t>(maxCLL & 0xFF);
        *p++ = static_cast<uint8_t>(maxFALL >> 8);
        *p++ = static_cast<uint8_t>(maxFALL & 0xFF);

        return payload;
    }

} // namespace nsdk::video

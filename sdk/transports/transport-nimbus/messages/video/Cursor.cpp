/*
 * NimbusStream SDK — Cursor Update Message Implementation
 *
 * AMD reference: sdk/transports/transport-amd/messages/video/Cursor.cpp
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * MIT License
 * Copyright (c) 2025 NimbusPlay. All rights reserved.
 */

#include "Cursor.h"
#include "transports/transport-nimbus/Channels.h"

namespace nsdk::transport_nimbus
{
    static constexpr const char* TAG_WIDTH = "Width";
    static constexpr const char* TAG_HEIGHT = "Height";
    static constexpr const char* TAG_PITCH = "Pitch";
    static constexpr const char* TAG_HOTSPOT_X = "HotspotX";
    static constexpr const char* TAG_HOTSPOT_Y = "HotspotY";
    static constexpr const char* TAG_CAPTURE_RESOLUTION_X = "CaptureResolutionX";
    static constexpr const char* TAG_CAPTURE_RESOLUTION_Y = "CaptureResolutionY";
    static constexpr const char* TAG_VISIBLE = "Visible";
    static constexpr const char* TAG_MONOCHROME = "Monochrome";

    CursorData::CursorData() :
        Message(uint8_t(VIDEO_OP_CODE::CURSOR))
    {
    }

    CursorData::CursorData(int32_t width, int32_t height, int32_t pitch,
                           int32_t hotspotX, int32_t hotspotY,
                           int32_t captureResolutionX, int32_t captureResolutionY,
                           bool visible, bool monochrome) :
        Message(uint8_t(VIDEO_OP_CODE::CURSOR)),
        m_Width(width), m_Height(height), m_Pitch(pitch),
        m_HotspotX(hotspotX), m_HotspotY(hotspotY),
        m_CaptureResolutionX(captureResolutionX), m_CaptureResolutionY(captureResolutionY),
        m_Visible(visible), m_Monochrome(monochrome)
    {
        nlohmann::json root;
        root[TAG_WIDTH] = m_Width;
        root[TAG_HEIGHT] = m_Height;
        root[TAG_PITCH] = m_Pitch;
        root[TAG_HOTSPOT_X] = m_HotspotX;
        root[TAG_HOTSPOT_Y] = m_HotspotY;
        root[TAG_CAPTURE_RESOLUTION_X] = m_CaptureResolutionX;
        root[TAG_CAPTURE_RESOLUTION_Y] = m_CaptureResolutionY;
        root[TAG_VISIBLE] = m_Visible;
        root[TAG_MONOCHROME] = m_Monochrome;
        m_Data += root.dump();
    }

    bool CursorData::FromJSON(const nlohmann::json& root)
    {
        if (root.contains(TAG_WIDTH))    root.at(TAG_WIDTH).get_to(m_Width);
        if (root.contains(TAG_HEIGHT))   root.at(TAG_HEIGHT).get_to(m_Height);
        if (root.contains(TAG_PITCH))    root.at(TAG_PITCH).get_to(m_Pitch);
        if (root.contains(TAG_HOTSPOT_X)) root.at(TAG_HOTSPOT_X).get_to(m_HotspotX);
        if (root.contains(TAG_HOTSPOT_Y)) root.at(TAG_HOTSPOT_Y).get_to(m_HotspotY);
        m_CaptureResolutionX = root.value(TAG_CAPTURE_RESOLUTION_X, 0);
        m_CaptureResolutionY = root.value(TAG_CAPTURE_RESOLUTION_Y, 0);
        if (root.contains(TAG_VISIBLE))     root.at(TAG_VISIBLE).get_to(m_Visible);
        if (root.contains(TAG_MONOCHROME))  root.at(TAG_MONOCHROME).get_to(m_Monochrome);
        return true;
    }

} // namespace nsdk::transport_nimbus

/*
 * NimbusStream SDK — Cursor Update Message
 *
 * AMD reference: sdk/transports/transport-amd/messages/video/Cursor.h
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * MIT License
 * Copyright (c) 2025 NimbusPlay. All rights reserved.
 */

#pragma once

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
#endif

#include "transports/transport-nimbus/messages/Message.h"
#include <string>

namespace nsdk::transport_nimbus
{
    class CursorData : public Message
    {
    public:
        CursorData();
        CursorData(int32_t width, int32_t height, int32_t pitch, int32_t hotspotX, int32_t hotspotY,
                   int32_t captureResolutionX, int32_t captureResolutionY, bool visible, bool monochrome);

        virtual bool FromJSON(const nlohmann::json& root) override;

        inline int32_t GetWidth() const noexcept { return m_Width; }
        inline int32_t GetHeight() const noexcept { return m_Height; }
        inline int32_t GetPitch() const noexcept { return m_Pitch; }
        inline int32_t GetHotspotX() const noexcept { return m_HotspotX; }
        inline int32_t GetHotspotY() const noexcept { return m_HotspotY; }
        inline int32_t GetCaptureResolutionX() const noexcept { return m_CaptureResolutionX; }
        inline int32_t GetCaptureResolutionY() const noexcept { return m_CaptureResolutionY; }
        inline bool GetVisible() const noexcept { return m_Visible; }
        inline bool GetMonochrome() const noexcept { return m_Monochrome; }

    private:
        int32_t m_Width = 0;
        int32_t m_Height = 0;
        int32_t m_Pitch = 0;
        int32_t m_HotspotX = 0;
        int32_t m_HotspotY = 0;
        int32_t m_CaptureResolutionX = 0;
        int32_t m_CaptureResolutionY = 0;
        bool    m_Visible = true;
        bool    m_Monochrome = false;
    };

} // namespace nsdk::transport_nimbus

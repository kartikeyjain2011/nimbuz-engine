/*
 * NimbusStream SDK — Mouse Cursor Manager (Client)
 * AMD ref: controllers/client/MouseCursor.h (ssdk::ctls::MouseCursor)
 * Namespace: nsdk::ctls
 *
 * Manages cursor shape, hotspot, position, and visibility on the client.
 * Receives cursor bitmap updates from the server via CursorCallback.
 *
 * AMD's base MouseCursor is minimal — just CursorCallback + a Cursor ptr.
 * Platform subclasses (MouseCursorWin, MouseCursorLnx) do the heavy lifting.
 * We add platform-independent cursor state management (bitmap storage,
 * dirty tracking, mask building) so platform subclasses stay thin.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "../ControllerTypes.h"
#include "../../transports/transport-common/ClientTransport.h"

#include <vector>
#include <mutex>
#include <memory>
#include <cstdint>

namespace nsdk::ctls
{
    class MouseCursor
        : public nsdk::transport_common::ClientTransport::CursorCallback
    {
    public:
        using Ptr = std::shared_ptr<MouseCursor>;

        MouseCursor() = default;
        virtual ~MouseCursor() = default;

        virtual void Present() {}

        // CursorCallback interface
        void OnCursorChanged(const nsdk::transport_common::Cursor& cursor) override;
        void OnCursorHidden() override;

        // Bitmap management
        void SetCursorBitmap(const uint8_t* data, size_t size, int32_t width, int32_t height);
        std::vector<uint8_t> GetBitmapData() const;
        void GetDimensions(int32_t& width, int32_t& height) const;

        // Position
        void    SetPosition(float x, float y);
        Float2D GetPosition() const;

        // Visibility
        void SetVisible(bool visible);
        bool IsVisible() const;

        // Hotspot
        Point GetHotspot() const;
        void  SetHotspot(int32_t x, int32_t y);

        // Cursor type
        bool IsMonochrome() const;

        // Server resolution for coordinate mapping
        Size GetServerResolution() const;

        // Dirty tracking — platform subclasses check & clear after recreating OS cursor
        bool IsDirty() const;
        void ClearDirty();

        // Visibility change tracking — for platform show/hide notifications
        bool HasVisibilityChanged() const;
        void ClearVisibilityChanged();

        // Cursor mask builders — used by platform subclasses to create OS cursors
        static void BuildColorCursorMasks(
            const uint8_t* bgra, int32_t width, int32_t height, int32_t pitch,
            std::vector<uint8_t>& andMask, std::vector<uint8_t>& xorMask);
        static void BuildMonoCursorMasks(
            const uint8_t* bgra, int32_t width, int32_t height, int32_t pitch,
            std::vector<uint8_t>& andMask, std::vector<uint8_t>& xorMask);

    protected:
        mutable std::recursive_mutex      m_cs;
        std::vector<uint8_t>    m_BitmapData;
        int32_t                 m_Width             = 0;
        int32_t                 m_Height            = 0;
        Point                   m_Hotspot           = {0, 0};
        float                   m_PosX              = 0.0f;
        float                   m_PosY              = 0.0f;
        bool                    m_Visible           = true;
        bool                    m_bMonochrome       = false;
        Size                    m_ServerResolution  = {0, 0};
        bool                    m_bCursorDirty      = false;
        bool                    m_bVisibilityChanged = false;
    };

} // namespace nsdk::ctls

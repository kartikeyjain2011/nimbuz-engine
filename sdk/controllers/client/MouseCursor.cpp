/*
 * NimbusStream SDK — Mouse Cursor Manager Implementation
 * AMD ref: controllers/client/MouseCursor.cpp (ssdk::ctls::MouseCursor)
 * Namespace: nsdk::ctls
 *
 * Platform-independent cursor management base. Handles cursor bitmap
 * storage, hotspot, position, visibility, and cursor change callbacks.
 *
 * AMD's base MouseCursor.cpp is minimal (empty OnCursorChanged/OnCursorHidden).
 * Platform subclasses (MouseCursorWin) do the real work. We put shared logic
 * here so platform subclasses stay thin — bitmap extraction from the transport
 * Cursor object, dirty tracking, and mask building utilities.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "MouseCursor.h"
#include <cstring>
#include <algorithm>

namespace nsdk::ctls
{
    // -------------------------------------------------------------------------
    // OnCursorChanged — receive cursor update from transport
    // AMD's base is empty; platform subclasses override. We extract bitmap
    // data from the transport Cursor object into our member storage so
    // platform subclasses can build OS cursors from it.
    // -------------------------------------------------------------------------
    void MouseCursor::OnCursorChanged(const nsdk::transport_common::Cursor& cursor)
    {
        std::lock_guard<std::recursive_mutex> lock(m_cs);

        bool wasVisible = m_Visible;

        // Extract bitmap from transport Cursor via GetBitmap(NSurfacePtr*)
        nsdk::transport_common::NSurfacePtr surface;
        // GetBitmap is non-const in the Cursor API, cast away const for the callback
        bool hasBitmap = const_cast<nsdk::transport_common::Cursor&>(cursor).GetBitmap(&surface);

        if (hasBitmap && surface && surface->GetData() != nullptr &&
            surface->size.width > 0 && surface->size.height > 0)
        {
            // Store bitmap data from the surface
            const uint8_t* src = surface->GetData();
            size_t dataSize = surface->GetDataSize();
            m_BitmapData.assign(src, src + dataSize);
            m_Width = surface->size.width;
            m_Height = surface->size.height;
            m_Visible = true;

            // Store hotspot from transport Cursor
            auto hs = cursor.GetHotspot();
            m_Hotspot = {hs.x, hs.y};

            // Store cursor type (monochrome vs color)
            m_bMonochrome = (cursor.GetType() == nsdk::transport_common::Cursor::Type::MONOCHROME);

            // Store server display resolution for coordinate mapping
            auto res = cursor.GetServerDisplayResolution();
            m_ServerResolution = {res.width, res.height};

            // Invalidate platform cursor handle (subclass will recreate)
            m_bCursorDirty = true;
        }
        else
        {
            // No valid bitmap — cursor is invisible
            m_BitmapData.clear();
            m_Width = 0;
            m_Height = 0;
            m_Visible = false;
            m_bCursorDirty = true;
        }

        // Track visibility change for platform notification
        if (wasVisible != m_Visible)
        {
            m_bVisibilityChanged = true;
        }
    }

    // -------------------------------------------------------------------------
    // OnCursorHidden — cursor hidden by server
    // AMD's base is empty; we clear state for platform subclasses.
    // -------------------------------------------------------------------------
    void MouseCursor::OnCursorHidden()
    {
        std::lock_guard<std::recursive_mutex> lock(m_cs);

        bool wasVisible = m_Visible;
        m_Visible = false;
        m_BitmapData.clear();
        m_Width = 0;
        m_Height = 0;
        m_bCursorDirty = true;

        if (wasVisible)
        {
            m_bVisibilityChanged = true;
        }
    }

    // -------------------------------------------------------------------------
    // SetCursorBitmap — direct bitmap update (for non-transport sources)
    // -------------------------------------------------------------------------
    void MouseCursor::SetCursorBitmap(const uint8_t* data, size_t size, int32_t width, int32_t height)
    {
        std::lock_guard<std::recursive_mutex> lock(m_cs);

        if (data != nullptr && size > 0 && width > 0 && height > 0)
        {
            m_BitmapData.assign(data, data + size);
            m_Width = width;
            m_Height = height;
            m_bCursorDirty = true;
        }
        else
        {
            m_BitmapData.clear();
            m_Width = 0;
            m_Height = 0;
            m_bCursorDirty = true;
        }
    }

    // -------------------------------------------------------------------------
    // GetBitmapData — thread-safe bitmap access (returns copy)
    // -------------------------------------------------------------------------
    std::vector<uint8_t> MouseCursor::GetBitmapData() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_cs);
        return m_BitmapData;
    }

    // -------------------------------------------------------------------------
    // GetDimensions — thread-safe dimension query
    // -------------------------------------------------------------------------
    void MouseCursor::GetDimensions(int32_t& width, int32_t& height) const
    {
        std::lock_guard<std::recursive_mutex> lock(m_cs);
        width = m_Width;
        height = m_Height;
    }

    // -------------------------------------------------------------------------
    // SetPosition — update cursor position (normalized coordinates)
    // -------------------------------------------------------------------------
    void MouseCursor::SetPosition(float x, float y)
    {
        std::lock_guard<std::recursive_mutex> lock(m_cs);
        m_PosX = x;
        m_PosY = y;
    }

    // -------------------------------------------------------------------------
    // GetPosition — thread-safe position query
    // -------------------------------------------------------------------------
    Float2D MouseCursor::GetPosition() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_cs);
        return {m_PosX, m_PosY};
    }

    // -------------------------------------------------------------------------
    // SetVisible — explicit visibility control
    // -------------------------------------------------------------------------
    void MouseCursor::SetVisible(bool visible)
    {
        std::lock_guard<std::recursive_mutex> lock(m_cs);
        if (m_Visible != visible)
        {
            m_Visible = visible;
            m_bVisibilityChanged = true;
        }
    }

    // -------------------------------------------------------------------------
    // IsVisible — thread-safe visibility query
    // -------------------------------------------------------------------------
    bool MouseCursor::IsVisible() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_cs);
        return m_Visible;
    }

    // -------------------------------------------------------------------------
    // GetHotspot — thread-safe hotspot query
    // -------------------------------------------------------------------------
    Point MouseCursor::GetHotspot() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_cs);
        return m_Hotspot;
    }

    // -------------------------------------------------------------------------
    // SetHotspot — update cursor hotspot
    // -------------------------------------------------------------------------
    void MouseCursor::SetHotspot(int32_t x, int32_t y)
    {
        std::lock_guard<std::recursive_mutex> lock(m_cs);
        m_Hotspot = {x, y};
        m_bCursorDirty = true;
    }

    // -------------------------------------------------------------------------
    // IsMonochrome — cursor type query
    // -------------------------------------------------------------------------
    bool MouseCursor::IsMonochrome() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_cs);
        return m_bMonochrome;
    }

    // -------------------------------------------------------------------------
    // GetServerResolution — server display resolution for coordinate mapping
    // -------------------------------------------------------------------------
    Size MouseCursor::GetServerResolution() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_cs);
        return m_ServerResolution;
    }

    // -------------------------------------------------------------------------
    // IsDirty / ClearDirty — dirty flag for platform cursor recreation
    // -------------------------------------------------------------------------
    bool MouseCursor::IsDirty() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_cs);
        return m_bCursorDirty;
    }

    void MouseCursor::ClearDirty()
    {
        std::lock_guard<std::recursive_mutex> lock(m_cs);
        m_bCursorDirty = false;
    }

    // -------------------------------------------------------------------------
    // HasVisibilityChanged / ClearVisibilityChanged
    // -------------------------------------------------------------------------
    bool MouseCursor::HasVisibilityChanged() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_cs);
        return m_bVisibilityChanged;
    }

    void MouseCursor::ClearVisibilityChanged()
    {
        std::lock_guard<std::recursive_mutex> lock(m_cs);
        m_bVisibilityChanged = false;
    }

    // -------------------------------------------------------------------------
    // BuildColorCursorMasks — create AND/XOR masks from BGRA bitmap
    // AMD's MouseCursorWin::CreateColorCursor builds masks for CreateIcon:
    //   - AND mask: 1 bit per pixel, 1=transparent (alpha==0)
    //   - XOR mask: 32bpp BGRA, RGB values for opaque pixels
    // -------------------------------------------------------------------------
    void MouseCursor::BuildColorCursorMasks(
        const uint8_t* bgra, int32_t width, int32_t height, int32_t pitch,
        std::vector<uint8_t>& andMask, std::vector<uint8_t>& xorMask)
    {
        if (bgra == nullptr || width <= 0 || height <= 0) return;

        size_t andSize = static_cast<size_t>((width + 7) / 8) * height;
        size_t xorSize = static_cast<size_t>(width) * 4 * height;

        andMask.resize(andSize, 0);
        xorMask.resize(xorSize, 0);

        for (int y = 0; y < height; ++y)
        {
            for (int x = 0; x < width; ++x)
            {
                const uint8_t* pixel = bgra + (y * pitch + x * 4);
                uint8_t b = pixel[0];
                uint8_t g = pixel[1];
                uint8_t r = pixel[2];
                uint8_t a = pixel[3];

                size_t andIdx = static_cast<size_t>((x + y * width) / 8);
                int andBit = 7 - (x % 8);
                size_t xorIdx = static_cast<size_t>((x + y * width) * 4);

                if (a == 0)
                {
                    // Transparent pixel
                    andMask[andIdx] |= (1 << andBit);
                    xorMask[xorIdx + 0] = 0;
                    xorMask[xorIdx + 1] = 0;
                    xorMask[xorIdx + 2] = 0;
                    xorMask[xorIdx + 3] = 0;
                }
                else
                {
                    // Opaque pixel
                    xorMask[xorIdx + 0] = b;
                    xorMask[xorIdx + 1] = g;
                    xorMask[xorIdx + 2] = r;
                    xorMask[xorIdx + 3] = a;
                }
            }
        }
    }

    // -------------------------------------------------------------------------
    // BuildMonoCursorMasks — create 1bpp AND/XOR masks from BGRA bitmap
    // AMD's MouseCursorWin::CreateMonoCursor builds 1bpp masks:
    //   - AND mask: 1=transparent (alpha==0), 1=invert (alpha!=0)
    //   - XOR mask: 0=black, 1=white/invert
    // -------------------------------------------------------------------------
    void MouseCursor::BuildMonoCursorMasks(
        const uint8_t* bgra, int32_t width, int32_t height, int32_t pitch,
        std::vector<uint8_t>& andMask, std::vector<uint8_t>& xorMask)
    {
        if (bgra == nullptr || width <= 0 || height <= 0) return;

        size_t maskSize = static_cast<size_t>(width / 8) * height;
        andMask.resize(maskSize, 0);
        xorMask.resize(maskSize, 0);

        for (int y = 0; y < height; ++y)
        {
            for (int x = 0; x < width; ++x)
            {
                const uint8_t* pixel = bgra + (y * pitch + x * 4);
                uint8_t a = pixel[3];

                size_t idx = static_cast<size_t>((x + y * width) / 8);
                int bit = 7 - (x % 8);

                if (a == 0)
                {
                    // Transparent
                    andMask[idx] |= (1 << bit);
                    // xorMask bit stays 0
                }
                else
                {
                    // Invert (monochrome cursor XOR rendering)
                    andMask[idx] |= (1 << bit);
                    xorMask[idx] |= (1 << bit);
                }
            }
        }
    }

} // namespace nsdk::ctls

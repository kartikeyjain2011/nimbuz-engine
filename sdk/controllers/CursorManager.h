/*
 * NimbusStream SDK — Cursor Shape/Visibility Manager
 * Namespace: nsdk::ctls
 *
 * Server-side cursor capture and distribution to connected clients.
 * Tracks cursor bitmap, hotspot, position, and visibility state.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "ControllerTypes.h"
#include <vector>
#include <mutex>
#include <cstdint>

namespace nsdk::ctls
{
    class CursorManager
    {
    public:
        struct CursorState
        {
            std::vector<uint8_t> bitmap;
            int32_t width = 0;
            int32_t height = 0;
            int32_t pitch = 0;
            Point   hotspot = {0, 0};
            Size    screenResolution = {1920, 1080};
            bool    visible = true;
            bool    monochrome = false;
        };

        CursorManager() = default;
        ~CursorManager() = default;

        void UpdateCursor(const CursorState& state);
        CursorState GetCursor() const;

        void SetPosition(float x, float y);
        Float2D GetPosition() const;

        void SetVisible(bool visible);
        bool IsVisible() const;

        bool HasChanged() const;
        void ClearChanged();

    private:
        mutable std::recursive_mutex  m_Mutex;
        CursorState         m_State;
        Float2D             m_Position = {0.0f, 0.0f};
        bool                m_bChanged = false;
    };

} // namespace nsdk::ctls

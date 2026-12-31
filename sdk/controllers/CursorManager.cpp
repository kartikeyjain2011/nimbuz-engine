/*
 * NimbusStream SDK — Cursor Manager Implementation
 * Namespace: nsdk::ctls
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "CursorManager.h"

namespace nsdk::ctls
{
    void CursorManager::UpdateCursor(const CursorState& state)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Mutex);
        m_State = state;
        m_bChanged = true;
    }

    CursorManager::CursorState CursorManager::GetCursor() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Mutex);
        return m_State;
    }

    void CursorManager::SetPosition(float x, float y)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Mutex);
        m_Position = {x, y};
        m_bChanged = true;
    }

    Float2D CursorManager::GetPosition() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Mutex);
        return m_Position;
    }

    void CursorManager::SetVisible(bool visible)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Mutex);
        if (m_State.visible != visible)
        {
            m_State.visible = visible;
            m_bChanged = true;
        }
    }

    bool CursorManager::IsVisible() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Mutex);
        return m_State.visible;
    }

    bool CursorManager::HasChanged() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Mutex);
        return m_bChanged;
    }

    void CursorManager::ClearChanged()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Mutex);
        m_bChanged = false;
    }

} // namespace nsdk::ctls

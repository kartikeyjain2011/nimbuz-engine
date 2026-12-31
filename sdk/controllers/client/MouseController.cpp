/*
 * NimbusStream SDK — Abstract Mouse Controller Implementation
 * AMD ref: controllers/client/MouseController.cpp
 * Namespace: nsdk::ctls
 *
 * Full implementation with:
 *   - MouseControllerConfig class with SetBlackBarsSize/SetMousePosition/
 *     SetFullScreen + getters, all with mutex + Notify pattern
 *   - Constructor creates MouseControllerConfig and attaches
 *   - CalculateMousePos with aspect-ratio-aware viewport mapping
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "MouseController.h"
#include "ControllerManager.h"

namespace nsdk::ctls
{
    // =========================================================================
    // MouseController
    // AMD: constructor creates MouseControllerConfig and attaches
    // =========================================================================
    MouseController::MouseController(ControllerManagerPtr pControllerManager)
        : ControllerBase(pControllerManager)
    {
        m_ID = DEVICE_MOUSE;
        m_Description = "Mouse";

        m_EventIDs.push_back(std::string(m_ID) + DEVICE_MOUSE_POS);
        m_EventIDs.push_back(std::string(m_ID) + DEVICE_MOUSE_L_CLICK);
        m_EventIDs.push_back(std::string(m_ID) + DEVICE_MOUSE_R_CLICK);
        m_EventIDs.push_back(std::string(m_ID) + DEVICE_MOUSE_M_CLICK);
        m_EventIDs.push_back(std::string(m_ID) + DEVICE_MOUSE_M_TRACK);

        // AMD: create MouseControllerConfig and attach as observer
        m_pConfig = std::make_shared<MouseControllerConfig>();
        m_pConfig->Attach(this);
    }

    MouseController::~MouseController() = default;

    void MouseController::Update()
    {
        UpdateFromServer();
    }

    // =========================================================================
    // GetMouseConfig — accessor for mouse-specific config
    // =========================================================================
    MouseControllerConfigPtr MouseController::GetMouseConfig() const
    {
        return std::static_pointer_cast<MouseControllerConfig>(m_pConfig);
    }

    // =========================================================================
    // OnConnectionEstablished — override to also notify config
    // =========================================================================
    void MouseController::OnConnectionEstablished()
    {
        ControllerBase::OnConnectionEstablished();
    }

    // =========================================================================
    // OnConnectionTerminated — override to reset mouse state
    // =========================================================================
    void MouseController::OnConnectionTerminated()
    {
        ControllerBase::OnConnectionTerminated();
        std::lock_guard<std::recursive_mutex> lock(m_Sect);
        m_LastMousePoint = {0, 0};
    }

    // =========================================================================
    // CalculateMousePos — aspect-ratio-aware viewport mapping
    // AMD: maps normalized mouse position to frame coordinates,
    // accounting for black bars when viewport and frame aspect ratios differ
    // =========================================================================
    void MouseController::CalculateMousePos(Float2D& mousePos, int32_t viewW, int32_t viewH,
                                            int32_t frameW, int32_t frameH) const noexcept
    {
        if (viewW <= 0 || viewH <= 0 || frameW <= 0 || frameH <= 0) return;

        double viewAR = static_cast<double>(viewW) / viewH;
        double frameAR = static_cast<double>(frameW) / frameH;

        if (std::abs(viewAR - frameAR) < 0.001)
        {
            // Same aspect ratio — direct mapping
            mousePos.x *= static_cast<float>(frameW);
            mousePos.y *= static_cast<float>(frameH);
        }
        else if (viewAR < frameAR)
        {
            // Viewport narrower than frame — black bars on sides
            int32_t vpW = static_cast<int32_t>(frameH * viewAR);
            int32_t left = (frameW - vpW) / 2;
            mousePos.x = left + mousePos.x * static_cast<float>(vpW);
            mousePos.y = mousePos.y * static_cast<float>(frameH);
        }
        else
        {
            // Viewport wider than frame — black bars top/bottom
            int32_t vpH = static_cast<int32_t>(frameW / viewAR);
            int32_t top = (frameH - vpH) / 2;
            mousePos.x = mousePos.x * static_cast<float>(frameW);
            mousePos.y = top + mousePos.y * static_cast<float>(vpH);
        }
    }

    // =========================================================================
    // MouseControllerConfig — config with mutex-protected getters/setters
    // AMD: each setter acquires lock, updates value, calls Notify()
    // =========================================================================

    void MouseControllerConfig::SetBlackBarsSize(const Size& size)
    {
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            m_BlackBarsSize = size;
        }
        Notify();
    }

    void MouseControllerConfig::SetMousePosition(const Float2D& mousePos)
    {
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            m_MousePosition = mousePos;
        }
        Notify();
    }

    void MouseControllerConfig::SetFullScreen(bool bFullScreen)
    {
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            m_bFullScreen = bFullScreen;
        }
        Notify();
    }

    Size MouseControllerConfig::GetBlackBarsSize() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_BlackBarsSize;
    }

    Float2D MouseControllerConfig::GetMousePosition() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_MousePosition;
    }

    bool MouseControllerConfig::IsFullScreen() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_bFullScreen;
    }

} // namespace nsdk::ctls

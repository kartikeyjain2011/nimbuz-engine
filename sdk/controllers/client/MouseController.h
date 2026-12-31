/*
 * NimbusStream SDK — Abstract Mouse Controller (Client)
 * AMD ref: controllers/client/MouseController.h (ssdk::ctls::MouseController)
 * Namespace: nsdk::ctls
 *
 * Base class for platform-specific mouse capture controllers.
 * Handles mouse position normalization with aspect-ratio-aware viewport mapping.
 * Includes MouseControllerConfig with black bars, mouse position, fullscreen state.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "ControllerBase.h"

namespace nsdk::ctls
{
    // =========================================================================
    // MouseControllerConfig — mouse-specific config with observer pattern
    // AMD: MouseControllerConfig with SetBlackBarsSize/SetMousePosition/
    // SetFullScreen + getters, all with mutex + Notify
    // =========================================================================
    class MouseControllerConfig : public ControllerConfig
    {
    public:
        using Ptr = std::shared_ptr<MouseControllerConfig>;

        void SetBlackBarsSize(const Size& size);
        void SetMousePosition(const Float2D& mousePos);
        void SetFullScreen(bool bFullScreen);

        Size    GetBlackBarsSize() const;
        Float2D GetMousePosition() const;
        bool    IsFullScreen() const;

    private:
        Size    m_BlackBarsSize{0, 0};
        Float2D m_MousePosition{0.0f, 0.0f};
        bool    m_bFullScreen = false;
    };

    using MouseControllerConfigPtr = std::shared_ptr<MouseControllerConfig>;

    // =========================================================================
    // MouseController — abstract base for platform-specific mouse capture
    // =========================================================================
    class MouseController : public ControllerBase
    {
    protected:
        explicit MouseController(ControllerManagerPtr pControllerManager);

    public:
        virtual ~MouseController();

        CTRL_DEVICE_TYPE GetType() const override { return CTRL_DEVICE_TYPE::MOUSE; }
        void Update() override;

        void OnConnectionEstablished() override;
        void OnConnectionTerminated() override;

        virtual Float2D GetMousePosition() const = 0;
        virtual bool    IsButtonDown(int button) const = 0;

        MouseControllerConfigPtr GetMouseConfig() const;

    protected:
        virtual void UpdateFromServer() = 0;

        void CalculateMousePos(Float2D& mousePos, int32_t viewW, int32_t viewH,
                               int32_t frameW, int32_t frameH) const noexcept;

        Point   m_LastMousePoint{0, 0};
        mutable std::recursive_mutex m_Sect;
    };

} // namespace nsdk::ctls

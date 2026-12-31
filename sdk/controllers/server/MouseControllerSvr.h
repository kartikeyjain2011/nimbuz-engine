/*
 * NimbusStream SDK — Server Mouse Controller
 * AMD ref: controllers/server/MouseControllerSvr.h (ssdk::ctls::svr::MouseController)
 * Namespace: nsdk::ctls::svr
 *
 * Server-side mouse controller: receives mouse events from client,
 * injects them into the OS, and polls/sends cursor position + bitmap.
 *
 * AMD's MouseControllerSvr has:
 *   - Pure virtual: GetScreenSize, GetDesktopRect, GetMousePosition,
 *     SendMouseInput, SendMouseButtonInput, SendMouseWheelInput
 *   - Concrete: Update (polls cursor), ProcessInputEvent (dispatches),
 *     UpdateMousePos, UpdateCursor
 *   - Cursor bitmap caching with update counter for reliability
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "ControllerBaseSvr.h"
#include <mutex>
#include <vector>

namespace nsdk::ctls::svr
{
    class MouseController : public ControllerBase
    {
    public:
        MouseController(ControllerManagerPtr pControllerManager);
        virtual ~MouseController() = default;

        typedef std::shared_ptr<MouseController> Ptr;

        enum class MouseButton : int32_t
        {
            LeftButton   = 0,
            MiddleButton = 1,
            RightButton  = 2,
            X1Button     = 3,   // back
            X2Button     = 4    // forward
        };

        virtual CTRL_DEVICE_TYPE GetType() const override { return CTRL_DEVICE_TYPE::MOUSE; }
        virtual void Update() override;
        virtual void ProcessInputEvent(const char* eventID, const nsdk::ctls::CtlEvent& event) override;
        virtual void OnConnectionEstablished() override;
        virtual void OnConnectionTerminated() override;

    protected:
        // Desktop geometry for multi-monitor support
        struct Rect { int32_t left = 0; int32_t top = 0; int32_t right = 0; int32_t bottom = 0; };

        // Cursor bitmap info for client-side rendering
        struct CursorInfo
        {
            int32_t width = 0;
            int32_t height = 0;
            int32_t hotspotX = 0;
            int32_t hotspotY = 0;
            int32_t screenWidth = 0;
            int32_t screenHeight = 0;
            bool visible = false;
            bool monochrome = false;
            std::vector<uint8_t> bitmapData;
        };

        // Platform-specific pure virtuals (implemented by WinMouseInjector, UinputMouseInjector)
        virtual Size GetScreenSize() const = 0;
        virtual void GetDesktopRect(Rect& rect) const = 0;
        virtual bool GetMousePosition(Point& pos) const = 0;
        virtual bool GetCursorInfo(CursorInfo& info) const = 0;
        virtual void SendMouseInput(Float2D position, bool isAbsolute) = 0;
        virtual void SendMouseButtonInput(MouseButton button, bool isDown) = 0;
        virtual void SendMouseWheelInput(int64_t distance) = 0;
        // Horizontal wheel. Default no-op so existing injectors stay valid;
        // WinMouseInjector and UinputMouseInjector override it.
        virtual void SendMouseHWheelInput(int64_t /*distance*/) {}

        // Injects a button edge and tracks it for release on disconnect.
        void InjectMouseButton(MouseButton button, bool isDown);

        // Cursor polling
        void UpdateMousePos();
        void UpdateCursor();

    protected:
        std::recursive_mutex              m_MouseGuard;
        Point                   m_LastMousePos           = {-1, -1};
        CursorInfo              m_LastCursorInfo;
        bool                    m_bSendLastCursorToNewUser      = false;
        bool                    m_bSendLastCursorPosToNewUser   = false;
        bool                    m_bLastMouseVisible             = false;
        uint8_t                 m_CursorUpdateCounter           = 0;
        uint8_t                 m_CursorPosUpdateCounter        = 0;
        uint8_t                 m_ButtonsDown                   = 0;    // bit = MouseButton
    };

} // namespace nsdk::ctls::svr

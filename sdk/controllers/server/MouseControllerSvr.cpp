/*
 * NimbusStream SDK — Server Mouse Controller Implementation
 * AMD ref: controllers/server/MouseControllerSvr.cpp (ssdk::ctls::svr::MouseController)
 * Namespace: nsdk::ctls::svr
 *
 * Server-side mouse controller: receives mouse events from client,
 * injects them into the OS, and polls/sends cursor position + bitmap
 * back to clients for client-side cursor rendering.
 *
 * AMD's MouseControllerSvr has:
 *   - Update() calls UpdateMousePos() + UpdateCursor()
 *   - UpdateMousePos(): poll physical cursor via GetMousePosition,
 *     normalize to screen coords with desktop rect offset for multi-monitor,
 *     send via transport MoveCursor(normX, normY).
 *     Cursor update counter: resend position N times after change for
 *     reliability over lossy network. Also resend on new user connection.
 *   - UpdateCursor(): capture cursor bitmap via AMFCursorCapture,
 *     cache cursor (AMF_REPEAT = use cached), build CursorData with
 *     width/height/pitch/hotspot/resolution/visible/monochrome,
 *     send via transport SetCursor(). Same counter logic for reliability.
 *   - ProcessInputEvent(): dispatch mouse events from client:
 *     - DEVICE_MOUSE_POS: Float2D position, absolute flag,
 *       offset by desktop rect for multi-monitor
 *     - DEVICE_MOUSE_L_CLICK: bool → left button
 *     - DEVICE_MOUSE_R_CLICK: bool → right button
 *     - DEVICE_MOUSE_M_CLICK: bool → middle button
 *     - DEVICE_MOUSE_M_TRACK: int64 → wheel delta
 *   - OnConnectionEstablished(): reset cursor state, force resend
 *     (m_bSendLastCursorToNewUser, m_bSendLastCursorPosToNewUser),
 *     reset counters, reset AMFCursorCapture
 *   - CURSOR_UPDATE_COUNTER_MAX = 3: send cursor N times after change
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "MouseControllerSvr.h"
#include "ControllerManagerSvr.h"
#include <cstring>
#include <cmath>

namespace nsdk::ctls::svr
{
    static constexpr uint8_t CURSOR_UPDATE_COUNTER_MAX = 3;

    // -------------------------------------------------------------------------
    // Constructor
    // -------------------------------------------------------------------------
    MouseController::MouseController(ControllerManagerPtr pControllerManager)
        : ControllerBase(pControllerManager)
    {
        m_ID = DEVICE_MOUSE;
    }

    // -------------------------------------------------------------------------
    // Update — called from ControllerManager update thread (1ms interval)
    // AMD: Update() { UpdateMousePos(); UpdateCursor(); }
    // -------------------------------------------------------------------------
    void MouseController::Update()
    {
        UpdateMousePos();
        UpdateCursor();
    }

    // -------------------------------------------------------------------------
    // UpdateMousePos — poll physical cursor and send to clients
    // AMD: acquire cursor position, offset by desktop rect for multi-monitor,
    // normalize to screen size, send via transport MoveCursor.
    // Resend logic: send if position changed, or new user connected,
    // or counter < CURSOR_UPDATE_COUNTER_MAX (for network reliability)
    // -------------------------------------------------------------------------
    void MouseController::UpdateMousePos()
    {
        if (GetState() != CTRL_DEVICE_STATE::CONNECTED) return;

        std::lock_guard<std::recursive_mutex> lock(m_MouseGuard);

        Point mousePosition = {};
        bool acquired = GetMousePosition(mousePosition);
        if (!acquired) return;

        // Determine if we should send: position changed, new user, or counter not full
        bool posChanged = (mousePosition.x != m_LastMousePos.x ||
                           mousePosition.y != m_LastMousePos.y);

        if (!posChanged && !m_bSendLastCursorPosToNewUser &&
            m_CursorPosUpdateCounter >= CURSOR_UPDATE_COUNTER_MAX)
        {
            return;
        }

        if (m_pControllerManager != nullptr)
        {
            auto pTransport = m_pControllerManager->GetServerTransport();
            if (pTransport != nullptr)
            {
                // Offset by desktop rect for multi-monitor support
                Rect desktopRect = {};
                GetDesktopRect(desktopRect);
                int32_t relX = mousePosition.x - desktopRect.left;
                int32_t relY = mousePosition.y - desktopRect.top;

                // Normalize to screen size
                Size screenSize = GetScreenSize();
                if (screenSize.width > 1 && screenSize.height > 1)
                {
                    float normX = static_cast<float>(relX) / static_cast<float>(screenSize.width - 1);
                    float normY = static_cast<float>(relY) / static_cast<float>(screenSize.height - 1);

                    pTransport->MoveCursor(normX, normY);
                }

                m_bSendLastCursorPosToNewUser = false;
                if (m_CursorPosUpdateCounter < CURSOR_UPDATE_COUNTER_MAX)
                {
                    m_CursorPosUpdateCounter++;
                }
            }
        }

        m_LastMousePos = mousePosition;
    }

    // -------------------------------------------------------------------------
    // UpdateCursor — capture cursor bitmap and send to clients
    // AMD: acquire cursor via AMFCursorCapture, use cached if AMF_REPEAT,
    // build CursorData with all properties, send via transport SetCursor.
    // Same counter logic: send if cursor changed, new user, or counter not full.
    // Track visibility changes to send hide/show transitions.
    // -------------------------------------------------------------------------
    void MouseController::UpdateCursor()
    {
        if (GetState() != CTRL_DEVICE_STATE::CONNECTED) return;
        if (m_pControllerManager == nullptr) return;

        auto pTransport = m_pControllerManager->GetServerTransport();
        if (pTransport == nullptr) return;

        // Acquire cursor info from platform
        CursorInfo cursorInfo = {};
        bool cursorChanged = GetCursorInfo(cursorInfo);

        // Determine if we should send
        if (!cursorChanged && !m_bSendLastCursorToNewUser &&
            m_CursorUpdateCounter >= CURSOR_UPDATE_COUNTER_MAX)
        {
            return;
        }

        // Use cached cursor if not changed (AMD: AMF_REPEAT → use m_pLastCursor)
        if (!cursorChanged)
        {
            cursorInfo = m_LastCursorInfo;
        }
        else
        {
            m_LastCursorInfo = cursorInfo;
            m_CursorUpdateCounter = 0;
        }

        // Send cursor if visible or was previously visible (to send hide transition)
        bool visible = cursorInfo.visible;
        if (visible || m_bLastMouseVisible)
        {
            std::lock_guard<std::recursive_mutex> lock(m_MouseGuard);

            // Build a Cursor object from the captured cursor info and send via transport
            nsdk::transport_common::Cursor::Type cursorType =
                cursorInfo.monochrome ? nsdk::transport_common::Cursor::Type::MONOCHROME
                                      : nsdk::transport_common::Cursor::Type::COLOR;

            nsdk::NPoint hotspot = {cursorInfo.hotspotX, cursorInfo.hotspotY};
            nsdk::NSize  resolution = {cursorInfo.screenWidth, cursorInfo.screenHeight};

            if (cursorInfo.visible && !cursorInfo.bitmapData.empty() &&
                cursorInfo.width > 0 && cursorInfo.height > 0)
            {
                // Build NSurface from captured bitmap data
                auto surfaceData = std::make_shared<std::vector<uint8_t>>(cursorInfo.bitmapData);
                nsdk::NSize surfaceSize = {cursorInfo.width, cursorInfo.height};
                size_t pitch = static_cast<size_t>(cursorInfo.width) * 4; // BGRA
                auto surface = std::make_shared<nsdk::transport_common::NSurface>(
                    surfaceData, surfaceSize, pitch);

                nsdk::transport_common::Cursor cursor(
                    surface, hotspot, resolution, cursorType);
                pTransport->SetCursor(cursor);
            }
            else
            {
                // Cursor hidden — use HideCursor API
                pTransport->HideCursor();
            }

            m_bSendLastCursorToNewUser = false;
            if (m_CursorUpdateCounter < CURSOR_UPDATE_COUNTER_MAX)
            {
                m_CursorUpdateCounter++;
            }
        }

        m_bLastMouseVisible = visible;
    }

    // -------------------------------------------------------------------------
    // ProcessInputEvent — dispatch mouse events from client
    // AMD handles: mouse position (Float2D with absolute flag),
    // L/R/M click (bool), wheel (int64)
    // -------------------------------------------------------------------------
    void MouseController::ProcessInputEvent(const char* eventID, const nsdk::ctls::CtlEvent& event)
    {
        if (std::strcmp(eventID, DEVICE_MOUSE_POS) == 0)
        {
            // Mouse position from client
            if (auto* pos = std::get_if<Float2D>(&event.value))
            {
                bool isAbsolute = (event.flags & DEVICE_MOUSE_POS_ABSOLUTE) != 0;

                Float2D adjusted = *pos;
#ifndef _WIN32
                // Windows injects absolute moves on the primary monitor only,
                // so an offset for the cursor's current monitor would misplace
                // the first move after the cursor leaves the primary.
                if (isAbsolute)
                {
                    // Offset by desktop rect for multi-monitor
                    Rect desktopRect = {};
                    GetDesktopRect(desktopRect);
                    Size screenSize = GetScreenSize();
                    if (screenSize.width > 0 && screenSize.height > 0)
                    {
                        adjusted.x += static_cast<float>(desktopRect.left) /
                                      static_cast<float>(screenSize.width);
                        adjusted.y += static_cast<float>(desktopRect.top) /
                                      static_cast<float>(screenSize.height);
                    }
                }
#endif

                std::lock_guard<std::recursive_mutex> lock(m_MouseGuard);
                SendMouseInput(adjusted, isAbsolute);
            }
        }
        else if (std::strcmp(eventID, DEVICE_MOUSE_L_CLICK) == 0)
        {
            if (auto* b = std::get_if<bool>(&event.value))
                InjectMouseButton(MouseButton::LeftButton, *b);
        }
        else if (std::strcmp(eventID, DEVICE_MOUSE_R_CLICK) == 0)
        {
            if (auto* b = std::get_if<bool>(&event.value))
                InjectMouseButton(MouseButton::RightButton, *b);
        }
        else if (std::strcmp(eventID, DEVICE_MOUSE_M_CLICK) == 0)
        {
            if (auto* b = std::get_if<bool>(&event.value))
                InjectMouseButton(MouseButton::MiddleButton, *b);
        }
        else if (std::strcmp(eventID, DEVICE_MOUSE_M_TRACK) == 0)
        {
            if (auto* v = std::get_if<int64_t>(&event.value))
                SendMouseWheelInput(*v);
        }
        else if (std::strcmp(eventID, DEVICE_MOUSE_X1_CLICK) == 0)
        {
            if (auto* b = std::get_if<bool>(&event.value))
                InjectMouseButton(MouseButton::X1Button, *b);
        }
        else if (std::strcmp(eventID, DEVICE_MOUSE_X2_CLICK) == 0)
        {
            if (auto* b = std::get_if<bool>(&event.value))
                InjectMouseButton(MouseButton::X2Button, *b);
        }
        else if (std::strcmp(eventID, DEVICE_MOUSE_H_TRACK) == 0)
        {
            if (auto* v = std::get_if<int64_t>(&event.value))
                SendMouseHWheelInput(*v);
        }
    }

    // -------------------------------------------------------------------------
    // OnConnectionEstablished — reset cursor state for new client
    // AMD: reset position to (-1,-1), force resend cursor and position,
    // reset update counters, reset AMFCursorCapture
    // -------------------------------------------------------------------------
    void MouseController::OnConnectionEstablished()
    {
        ControllerBase::OnConnectionEstablished();

        std::lock_guard<std::recursive_mutex> lock(m_MouseGuard);
        m_LastMousePos = {-1, -1};
        m_bSendLastCursorToNewUser = true;
        m_bSendLastCursorPosToNewUser = true;
        m_CursorUpdateCounter = 0;
        m_CursorPosUpdateCounter = 0;
    }

    // -------------------------------------------------------------------------
    // InjectMouseButton — inject a button edge and remember what is held
    // -------------------------------------------------------------------------
    void MouseController::InjectMouseButton(MouseButton button, bool isDown)
    {
        std::lock_guard<std::recursive_mutex> lock(m_MouseGuard);
        const uint8_t bit = static_cast<uint8_t>(1u << static_cast<uint32_t>(button));
        if (isDown)
            m_ButtonsDown = static_cast<uint8_t>(m_ButtonsDown | bit);
        else
            m_ButtonsDown = static_cast<uint8_t>(m_ButtonsDown & ~bit);
        SendMouseButtonInput(button, isDown);
    }

    // -------------------------------------------------------------------------
    // OnConnectionTerminated — a dropped session never delivers its button-ups
    // -------------------------------------------------------------------------
    void MouseController::OnConnectionTerminated()
    {
        {
            std::lock_guard<std::recursive_mutex> lock(m_MouseGuard);
            for (uint32_t i = 0; i < 5; ++i)
            {
                if ((m_ButtonsDown & (1u << i)) != 0)
                    InjectMouseButton(static_cast<MouseButton>(i), false);
            }
        }
        ControllerBase::OnConnectionTerminated();
    }

} // namespace nsdk::ctls::svr

/*
 * NimbusStream SDK — XDG Desktop Portal D-Bus Interface
 * AMD ref: controllers/xdg/XDGDesktopPortal.h (ssdk::ctls::XDGDesktopPortal)
 * Namespace: nsdk::ctls
 *
 * D-Bus connection to org.freedesktop.portal.Desktop.
 * Session creation and PipeWire integration for Wayland compositors.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#if defined(__linux__) && !defined(__ANDROID__)

#include "DBusConnection.h"
#include "XdgRemoteDesktop.h"
#include "../ControllerTypes.h"
#include <mutex>

namespace nsdk::ctls
{
    class XdgDesktopPortal
    {
    public:
        XdgDesktopPortal();
        ~XdgDesktopPortal();

        bool Initialize();
        void Terminate();

        bool NotifyPointerMotion(int dx, int dy);
        bool NotifyPointerMotionAbsolute(int x, int y);
        bool NotifyPointerButton(int32_t button, bool pressed);
        bool NotifyPointerAxis(double dx, double dy);
        bool NotifyKeyboardKeysym(uint32_t keysym, bool pressed);

        void SetScreenResolution(int32_t width, int32_t height);
        Size GetScreenResolution() const;
        bool IsInitialized() const;

    private:
        DBusConnection      m_dbus;
        XdgRemoteDesktop    m_remoteDesktop;
        Size                m_ScreenResolution{1920, 1080};
        mutable std::recursive_mutex  m_Mutex;
        bool                m_bInitialized = false;
    };

} // namespace nsdk::ctls

#endif

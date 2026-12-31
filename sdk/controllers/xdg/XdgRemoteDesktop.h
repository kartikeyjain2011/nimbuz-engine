/*
 * NimbusStream SDK — XDG RemoteDesktop Portal
 * AMD ref: controllers/xdg/XDGRDPortalConnection.h
 * Namespace: nsdk::ctls
 *
 * org.freedesktop.portal.RemoteDesktop interface.
 * NotifyPointerMotion, NotifyKeyboardKeysym for input injection on Wayland.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#if defined(__linux__) && !defined(__ANDROID__)

#include "DBusConnection.h"
#include <string>

namespace nsdk::ctls
{
    class XdgRemoteDesktop
    {
    public:
        static constexpr int SOURCE_KEYBOARD    = (1 << 0);
        static constexpr int SOURCE_POINTER     = (1 << 1);
        static constexpr int SOURCE_TOUCHSCREEN = (1 << 2);

        XdgRemoteDesktop() = default;
        ~XdgRemoteDesktop();

        bool Initialize(DBusConnection* pDBus);
        void Terminate();

        bool CreateSession();
        bool SelectDevices(int sourceTypes);
        bool Start();

        bool NotifyPointerMotion(double dx, double dy);
        bool NotifyPointerMotionAbsolute(double x, double y);
        bool NotifyPointerButton(int32_t button, bool pressed);
        bool NotifyPointerAxis(double dx, double dy);
        bool NotifyKeyboardKeysym(uint32_t keysym, bool pressed);

        bool GetAvailableDeviceTypes(uint32_t& types);

    private:
        static constexpr const char* PORTAL_DEST = "org.freedesktop.portal.Desktop";
        static constexpr const char* PORTAL_PATH = "/org/freedesktop/portal/desktop";
        static constexpr const char* RD_IFACE = "org.freedesktop.portal.RemoteDesktop";

        DBusConnection* m_pDBus = nullptr;
        std::string     m_SessionHandle;
        uint32_t        m_NodeId = 0;
    };

} // namespace nsdk::ctls

#endif

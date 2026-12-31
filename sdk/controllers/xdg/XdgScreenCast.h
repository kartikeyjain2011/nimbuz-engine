/*
 * NimbusStream SDK — XDG ScreenCast Portal
 * AMD ref: (partial in XDGDesktopPortal)
 * Namespace: nsdk::ctls
 *
 * org.freedesktop.portal.ScreenCast for PipeWire screen capture on Wayland.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#if defined(__linux__) && !defined(__ANDROID__)

#include "DBusConnection.h"
#include <string>

namespace nsdk::ctls
{
    class XdgScreenCast
    {
    public:
        XdgScreenCast() = default;
        ~XdgScreenCast();

        bool Initialize(DBusConnection* pDBus);
        void Terminate();

        bool CreateSession();
        bool SelectSources(bool allowMultiple);
        bool Start();

        int32_t GetPipeWireFd() const { return m_PipeWireFd; }
        uint32_t GetNodeId() const { return m_NodeId; }

    private:
        static constexpr const char* PORTAL_DEST = "org.freedesktop.portal.Desktop";
        static constexpr const char* PORTAL_PATH = "/org/freedesktop/portal/desktop";
        static constexpr const char* SC_IFACE = "org.freedesktop.portal.ScreenCast";

        DBusConnection* m_pDBus = nullptr;
        std::string     m_SessionHandle;
        int32_t         m_PipeWireFd = -1;
        uint32_t        m_NodeId = 0;
    };

} // namespace nsdk::ctls

#endif

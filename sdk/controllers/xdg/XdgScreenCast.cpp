/*
 * NimbusStream SDK — XDG ScreenCast Portal Implementation
 * Namespace: nsdk::ctls
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#if defined(__linux__) && !defined(__ANDROID__)

#include "XdgScreenCast.h"
#include <unistd.h>

namespace nsdk::ctls
{
    XdgScreenCast::~XdgScreenCast() { Terminate(); }

    bool XdgScreenCast::Initialize(DBusConnection* pDBus)
    {
        m_pDBus = pDBus;
        return m_pDBus != nullptr && m_pDBus->GetBus() != nullptr;
    }

    void XdgScreenCast::Terminate()
    {
        if (m_PipeWireFd >= 0) { close(m_PipeWireFd); m_PipeWireFd = -1; }
        m_SessionHandle.clear();
        m_pDBus = nullptr;
    }

    bool XdgScreenCast::CreateSession()
    {
        if (!m_pDBus) return false;
        sd_bus_message* reply = nullptr;
        int r = sd_bus_call_method(m_pDBus->GetBus(), PORTAL_DEST, PORTAL_PATH, SC_IFACE,
            "CreateSession", nullptr, &reply, "a{sv}", 1,
            "session_handle_token", "s", "nimbus_sc_session");
        if (r < 0) return false;

        const char* handle = nullptr;
        r = sd_bus_message_read(reply, "o", &handle);
        sd_bus_message_unref(reply);
        if (r >= 0 && handle) { m_SessionHandle = handle; return true; }
        return false;
    }

    bool XdgScreenCast::SelectSources(bool allowMultiple)
    {
        if (!m_pDBus || m_SessionHandle.empty()) return false;
        sd_bus_message* reply = nullptr;
        uint32_t sourceType = 1; // MONITOR
        int r = sd_bus_call_method(m_pDBus->GetBus(), PORTAL_DEST, PORTAL_PATH, SC_IFACE,
            "SelectSources", nullptr, &reply, "oa{sv}", m_SessionHandle.c_str(), 2,
            "types", "u", sourceType,
            "multiple", "b", allowMultiple ? 1 : 0);
        if (reply) sd_bus_message_unref(reply);
        return r >= 0;
    }

    bool XdgScreenCast::Start()
    {
        if (!m_pDBus || m_SessionHandle.empty()) return false;
        sd_bus_message* reply = nullptr;
        int r = sd_bus_call_method(m_pDBus->GetBus(), PORTAL_DEST, PORTAL_PATH, SC_IFACE,
            "Start", nullptr, &reply, "osa{sv}", m_SessionHandle.c_str(), "", 0);
        if (r < 0) return false;

        // Extract PipeWire fd from response
        r = sd_bus_call_method(m_pDBus->GetBus(), PORTAL_DEST, PORTAL_PATH, SC_IFACE,
            "OpenPipeWireRemote", nullptr, &reply, "oa{sv}", m_SessionHandle.c_str(), 0);
        if (r >= 0 && reply)
        {
            r = sd_bus_message_read(reply, "h", &m_PipeWireFd);
            sd_bus_message_unref(reply);
        }
        return m_PipeWireFd >= 0;
    }

} // namespace nsdk::ctls

#endif

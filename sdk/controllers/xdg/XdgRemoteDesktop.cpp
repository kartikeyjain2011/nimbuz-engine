/*
 * NimbusStream SDK — XDG RemoteDesktop Portal Implementation
 * AMD ref: controllers/xdg/XDGRDPortalConnection.cpp
 * Namespace: nsdk::ctls
 *
 * D-Bus interface to org.freedesktop.portal.RemoteDesktop for Wayland
 * input injection. Implements the full XDG portal session lifecycle:
 *   - CreateSession: establish a portal session with handle tokens
 *   - SelectDevices: request pointer/keyboard device access
 *   - Start: begin the session (may prompt user for permission)
 *   - NotifyPointerMotion: relative pointer movement
 *   - NotifyPointerMotionAbsolute: absolute pointer positioning
 *   - NotifyKeyboardKeysym: keyboard key press/release
 *
 * AMD's XDGRDPortalConnection has:
 *   - Full sd-bus message construction with a{sv} dict entries
 *   - Response slot creation for async D-Bus signal handling
 *   - CreateSession with handle_token and session_handle_token
 *   - SelectDevices with source type and optional restore_token
 *   - Start with AbortController for cancellation during user prompt
 *   - NotifyPointerMotion with session handle + options dict + dx/dy
 *   - NotifyPointerMotionAbsolute with stream node (0) + x/y coords
 *   - GetPropertyTrivial for querying AvailableDeviceTypes
 *   - Proper container enter/exit for parsing response dictionaries
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#if defined(__linux__) && !defined(__ANDROID__)

#include "XdgRemoteDesktop.h"
#include <systemd/sd-bus.h>
#include <cstdio>
#include <cstring>
#include <algorithm>

namespace nsdk::ctls
{
    // -------------------------------------------------------------------------
    // Portal D-Bus constants
    // -------------------------------------------------------------------------
    static const char* XDG_PORTAL_REQUEST_INTERFACE = "org.freedesktop.portal.Request";
    static const char* XDG_PORTAL_CREATE_SESSION_METHOD = "CreateSession";
    static const char* XDG_PORTAL_SELECT_DEVICES_METHOD = "SelectDevices";
    static const char* XDG_PORTAL_START_METHOD = "Start";
    static const char* XDG_PORTAL_NOTIFYPOINTER_METHOD = "NotifyPointerMotion";
    static const char* XDG_PORTAL_NOTIFYPOINTER_ABSOLUTE_METHOD = "NotifyPointerMotionAbsolute";
    static const char* XDG_PORTAL_NOTIFYKEYBOARD_METHOD = "NotifyKeyboardKeysym";

    static constexpr const char* NIMBUS_HANDLE_TOKEN = "nimbus_rd_handle";
    static constexpr const char* NIMBUS_SESSION_TOKEN = "nimbus_rd_session";

    // -------------------------------------------------------------------------
    // Helper: build expected response handle path from unique bus name
    // -------------------------------------------------------------------------
    static std::string GetExpectedHandle(sd_bus* bus, const char* handleToken)
    {
        const char* uniqueName = nullptr;
        sd_bus_get_unique_name(bus, &uniqueName);
        if (uniqueName == nullptr) return {};

        std::string sender(uniqueName);
        std::replace(sender.begin(), sender.end(), '.', '_');
        if (!sender.empty() && sender[0] == ':')
            sender.erase(0, 1);

        return std::string("/org/freedesktop/portal/desktop/request/") + sender + "/" + handleToken;
    }

    // -------------------------------------------------------------------------
    // Helper: wait for D-Bus response signal on a match slot
    // -------------------------------------------------------------------------
    static int WaitForResponse(sd_bus* bus, sd_bus_slot* slot, int timeoutSec)
    {
        for (int i = 0; i < timeoutSec * 100; ++i)
        {
            int r = sd_bus_process(bus, nullptr);
            if (r < 0) return r;
            if (r > 0) continue;

            r = sd_bus_wait(bus, 10000); // 10ms
            if (r < 0) return r;
        }
        return -ETIMEDOUT;
    }

    // -------------------------------------------------------------------------
    // Response callback data
    // -------------------------------------------------------------------------
    struct ResponseData
    {
        bool received = false;
        uint32_t result = UINT32_MAX;
        std::string sessionHandle;
    };

    static int OnResponseCallback(sd_bus_message* msg, void* userdata, sd_bus_error* /*error*/)
    {
        auto* data = static_cast<ResponseData*>(userdata);
        data->received = true;

        // Read response code
        int r = sd_bus_message_read(msg, "u", &data->result);
        if (r < 0) return 0;

        // Try to read session_handle from response dict
        r = sd_bus_message_enter_container(msg, 'a', "{sv}");
        if (r >= 0)
        {
            while (sd_bus_message_enter_container(msg, 'e', "sv") > 0)
            {
                const char* key = nullptr;
                sd_bus_message_read_basic(msg, 's', &key);

                if (key && std::strcmp(key, "session_handle") == 0)
                {
                    sd_bus_message_enter_container(msg, 'v', "s");
                    const char* val = nullptr;
                    sd_bus_message_read_basic(msg, 's', &val);
                    if (val) data->sessionHandle = val;
                    sd_bus_message_exit_container(msg);
                }
                else
                {
                    sd_bus_message_skip(msg, "v");
                }
                sd_bus_message_exit_container(msg);
            }
            sd_bus_message_exit_container(msg);
        }

        return 0;
    }

    // -------------------------------------------------------------------------
    // Destructor
    // -------------------------------------------------------------------------
    XdgRemoteDesktop::~XdgRemoteDesktop()
    {
        Terminate();
    }

    // -------------------------------------------------------------------------
    // Initialize — store D-Bus connection reference
    // -------------------------------------------------------------------------
    bool XdgRemoteDesktop::Initialize(DBusConnection* pDBus)
    {
        if (pDBus == nullptr || pDBus->GetBus() == nullptr)
            return false;

        m_pDBus = pDBus;
        return true;
    }

    // -------------------------------------------------------------------------
    // Terminate — clear session state
    // -------------------------------------------------------------------------
    void XdgRemoteDesktop::Terminate()
    {
        m_SessionHandle.clear();
        m_pDBus = nullptr;
    }

    // -------------------------------------------------------------------------
    // GetPropertyTrivial — query a portal property
    // AMD uses sd_bus_get_property_trivial for AvailableDeviceTypes
    // -------------------------------------------------------------------------
    bool XdgRemoteDesktop::GetAvailableDeviceTypes(uint32_t& types)
    {
        if (!m_pDBus || !m_pDBus->GetBus()) return false;

        sd_bus_error error = SD_BUS_ERROR_NULL;
        int r = sd_bus_get_property_trivial(
            m_pDBus->GetBus(),
            PORTAL_DEST,
            PORTAL_PATH,
            RD_IFACE,
            "AvailableDeviceTypes",
            &error,
            'u',
            &types
        );
        sd_bus_error_free(&error);
        return r >= 0;
    }

    // -------------------------------------------------------------------------
    // CreateSession — establish a RemoteDesktop portal session
    // AMD constructs a{sv} with handle_token and session_handle_token,
    // sends CreateSession, then waits for async Response signal
    // -------------------------------------------------------------------------
    bool XdgRemoteDesktop::CreateSession()
    {
        if (!m_pDBus || !m_pDBus->GetBus()) return false;

        sd_bus* bus = m_pDBus->GetBus();

        // Set up response signal match
        std::string expectedHandle = GetExpectedHandle(bus, NIMBUS_HANDLE_TOKEN);
        if (expectedHandle.empty()) return false;

        ResponseData responseData;
        sd_bus_slot* slot = nullptr;
        int r = sd_bus_match_signal(bus, &slot,
            nullptr, expectedHandle.c_str(),
            XDG_PORTAL_REQUEST_INTERFACE, "Response",
            OnResponseCallback, &responseData);
        if (r < 0) return false;

        // Build CreateSession message with options dict
        sd_bus_message* msg = nullptr;
        r = sd_bus_message_new_method_call(bus, &msg,
            PORTAL_DEST, PORTAL_PATH, RD_IFACE,
            XDG_PORTAL_CREATE_SESSION_METHOD);
        if (r < 0) { sd_bus_slot_unref(slot); return false; }

        // Options: a{sv} with handle_token and session_handle_token
        sd_bus_message_open_container(msg, 'a', "{sv}");

        sd_bus_message_open_container(msg, 'e', "sv");
        sd_bus_message_append(msg, "s", "handle_token");
        sd_bus_message_open_container(msg, 'v', "s");
        sd_bus_message_append(msg, "s", NIMBUS_HANDLE_TOKEN);
        sd_bus_message_close_container(msg);
        sd_bus_message_close_container(msg);

        sd_bus_message_open_container(msg, 'e', "sv");
        sd_bus_message_append(msg, "s", "session_handle_token");
        sd_bus_message_open_container(msg, 'v', "s");
        sd_bus_message_append(msg, "s", NIMBUS_SESSION_TOKEN);
        sd_bus_message_close_container(msg);
        sd_bus_message_close_container(msg);

        sd_bus_message_close_container(msg);

        // Send and get immediate reply (object path)
        sd_bus_error error = SD_BUS_ERROR_NULL;
        sd_bus_message* reply = nullptr;
        r = sd_bus_call(bus, msg, 0, &error, &reply);
        sd_bus_message_unref(msg);

        if (r < 0)
        {
            sd_bus_error_free(&error);
            sd_bus_slot_unref(slot);
            return false;
        }

        const char* handle = nullptr;
        sd_bus_message_read(reply, "o", &handle);
        sd_bus_message_unref(reply);
        sd_bus_error_free(&error);

        // Wait for async Response signal
        for (int i = 0; i < 10000 && !responseData.received; ++i)
        {
            r = sd_bus_process(bus, nullptr);
            if (r < 0) break;
            if (r == 0) sd_bus_wait(bus, 10000);
        }

        sd_bus_slot_unref(slot);

        if (!responseData.received || responseData.result != 0)
            return false;

        m_SessionHandle = responseData.sessionHandle;
        return !m_SessionHandle.empty();
    }

    // -------------------------------------------------------------------------
    // SelectDevices — request access to pointer/keyboard devices
    // AMD sends session handle + options dict with handle_token, types,
    // and optional restore_token
    // -------------------------------------------------------------------------
    bool XdgRemoteDesktop::SelectDevices(int sourceTypes)
    {
        if (!m_pDBus || !m_pDBus->GetBus() || m_SessionHandle.empty())
            return false;

        sd_bus* bus = m_pDBus->GetBus();

        // Set up response signal match
        std::string expectedHandle = GetExpectedHandle(bus, NIMBUS_HANDLE_TOKEN);
        ResponseData responseData;
        sd_bus_slot* slot = nullptr;
        sd_bus_match_signal(bus, &slot, nullptr, expectedHandle.c_str(),
            XDG_PORTAL_REQUEST_INTERFACE, "Response",
            OnResponseCallback, &responseData);

        // Build SelectDevices message
        sd_bus_message* msg = nullptr;
        sd_bus_message_new_method_call(bus, &msg,
            PORTAL_DEST, PORTAL_PATH, RD_IFACE,
            XDG_PORTAL_SELECT_DEVICES_METHOD);

        // Session handle
        sd_bus_message_append(msg, "o", m_SessionHandle.c_str());

        // Options dict: handle_token + types
        sd_bus_message_open_container(msg, 'a', "{sv}");

        sd_bus_message_open_container(msg, 'e', "sv");
        sd_bus_message_append(msg, "s", "handle_token");
        sd_bus_message_open_container(msg, 'v', "s");
        sd_bus_message_append(msg, "s", NIMBUS_HANDLE_TOKEN);
        sd_bus_message_close_container(msg);
        sd_bus_message_close_container(msg);

        sd_bus_message_open_container(msg, 'e', "sv");
        sd_bus_message_append(msg, "s", "types");
        sd_bus_message_open_container(msg, 'v', "u");
        sd_bus_message_append(msg, "u", static_cast<uint32_t>(sourceTypes));
        sd_bus_message_close_container(msg);
        sd_bus_message_close_container(msg);

        sd_bus_message_close_container(msg);

        // Send
        sd_bus_error error = SD_BUS_ERROR_NULL;
        sd_bus_message* reply = nullptr;
        int r = sd_bus_call(bus, msg, 0, &error, &reply);
        sd_bus_message_unref(msg);

        if (r < 0)
        {
            sd_bus_error_free(&error);
            sd_bus_slot_unref(slot);
            return false;
        }

        const char* handle = nullptr;
        sd_bus_message_read(reply, "o", &handle);
        sd_bus_message_unref(reply);
        sd_bus_error_free(&error);

        // Wait for response
        for (int i = 0; i < 10000 && !responseData.received; ++i)
        {
            r = sd_bus_process(bus, nullptr);
            if (r < 0) break;
            if (r == 0) sd_bus_wait(bus, 10000);
        }

        sd_bus_slot_unref(slot);
        return responseData.received && responseData.result == 0;
    }

    // -------------------------------------------------------------------------
    // Start — begin the RemoteDesktop session
    // AMD passes AbortController for cancellation during user permission prompt.
    // We use a simple timeout-based wait.
    // -------------------------------------------------------------------------
    bool XdgRemoteDesktop::Start()
    {
        if (!m_pDBus || !m_pDBus->GetBus() || m_SessionHandle.empty())
            return false;

        sd_bus* bus = m_pDBus->GetBus();

        // Set up response signal match
        std::string expectedHandle = GetExpectedHandle(bus, NIMBUS_HANDLE_TOKEN);
        ResponseData responseData;
        sd_bus_slot* slot = nullptr;
        sd_bus_match_signal(bus, &slot, nullptr, expectedHandle.c_str(),
            XDG_PORTAL_REQUEST_INTERFACE, "Response",
            OnResponseCallback, &responseData);

        // Build Start message
        sd_bus_message* msg = nullptr;
        sd_bus_message_new_method_call(bus, &msg,
            PORTAL_DEST, PORTAL_PATH, RD_IFACE,
            XDG_PORTAL_START_METHOD);

        // Session handle + parent window (empty string)
        sd_bus_message_append(msg, "o", m_SessionHandle.c_str());
        sd_bus_message_append(msg, "s", "");

        // Options dict with handle_token
        sd_bus_message_open_container(msg, 'a', "{sv}");
        sd_bus_message_open_container(msg, 'e', "sv");
        sd_bus_message_append(msg, "s", "handle_token");
        sd_bus_message_open_container(msg, 'v', "s");
        sd_bus_message_append(msg, "s", NIMBUS_HANDLE_TOKEN);
        sd_bus_message_close_container(msg);
        sd_bus_message_close_container(msg);
        sd_bus_message_close_container(msg);

        // Send
        sd_bus_error error = SD_BUS_ERROR_NULL;
        sd_bus_message* reply = nullptr;
        int r = sd_bus_call(bus, msg, 0, &error, &reply);
        sd_bus_message_unref(msg);

        if (r < 0)
        {
            sd_bus_error_free(&error);
            sd_bus_slot_unref(slot);
            return false;
        }

        const char* handle = nullptr;
        sd_bus_message_read(reply, "o", &handle);
        sd_bus_message_unref(reply);
        sd_bus_error_free(&error);

        // Wait for response — user may need to approve, so longer timeout
        for (int i = 0; i < 600000 && !responseData.received; ++i)
        {
            r = sd_bus_process(bus, nullptr);
            if (r < 0) break;
            if (r == 0) sd_bus_wait(bus, 10000);
        }

        sd_bus_slot_unref(slot);
        return responseData.received && responseData.result == 0;
    }

    // -------------------------------------------------------------------------
    // NotifyPointerMotion — relative pointer movement
    // AMD sends: session_handle (o), options a{sv}, dx (d), dy (d)
    // -------------------------------------------------------------------------
    bool XdgRemoteDesktop::NotifyPointerMotion(double dx, double dy)
    {
        if (!m_pDBus || !m_pDBus->GetBus() || m_SessionHandle.empty())
            return false;

        sd_bus* bus = m_pDBus->GetBus();

        sd_bus_message* msg = nullptr;
        int r = sd_bus_message_new_method_call(bus, &msg,
            PORTAL_DEST, PORTAL_PATH, RD_IFACE,
            XDG_PORTAL_NOTIFYPOINTER_METHOD);
        if (r < 0) return false;

        // Session handle
        sd_bus_message_append(msg, "o", m_SessionHandle.c_str());

        // Empty options dict
        sd_bus_message_open_container(msg, 'a', "{sv}");
        sd_bus_message_close_container(msg);

        // dx, dy
        sd_bus_message_append(msg, "d", dx);
        sd_bus_message_append(msg, "d", dy);

        sd_bus_error error = SD_BUS_ERROR_NULL;
        sd_bus_message* reply = nullptr;
        r = sd_bus_call(bus, msg, 0, &error, &reply);
        sd_bus_message_unref(msg);
        if (reply) sd_bus_message_unref(reply);
        sd_bus_error_free(&error);

        return r >= 0;
    }

    // -------------------------------------------------------------------------
    // NotifyPointerMotionAbsolute — absolute pointer positioning
    // AMD sends: session_handle (o), options a{sv}, stream (u=0), x (d), y (d)
    // Stream 0 = primary screen (not tied to a specific PipeWire stream)
    // -------------------------------------------------------------------------
    bool XdgRemoteDesktop::NotifyPointerMotionAbsolute(double x, double y)
    {
        if (!m_pDBus || !m_pDBus->GetBus() || m_SessionHandle.empty())
            return false;

        sd_bus* bus = m_pDBus->GetBus();

        sd_bus_message* msg = nullptr;
        int r = sd_bus_message_new_method_call(bus, &msg,
            PORTAL_DEST, PORTAL_PATH, RD_IFACE,
            XDG_PORTAL_NOTIFYPOINTER_ABSOLUTE_METHOD);
        if (r < 0) return false;

        // Session handle
        sd_bus_message_append(msg, "o", m_SessionHandle.c_str());

        // Empty options dict
        sd_bus_message_open_container(msg, 'a', "{sv}");
        sd_bus_message_close_container(msg);

        // Stream node ID (0 = primary screen)
        sd_bus_message_append(msg, "u", m_NodeId);

        // Absolute coordinates
        sd_bus_message_append(msg, "d", x);
        sd_bus_message_append(msg, "d", y);

        sd_bus_error error = SD_BUS_ERROR_NULL;
        sd_bus_message* reply = nullptr;
        r = sd_bus_call(bus, msg, 0, &error, &reply);
        sd_bus_message_unref(msg);
        if (reply) sd_bus_message_unref(reply);
        sd_bus_error_free(&error);

        return r >= 0;
    }

    // -------------------------------------------------------------------------
    // NotifyKeyboardKeysym — keyboard key press/release
    // Sends keysym + pressed state through the RemoteDesktop portal
    // -------------------------------------------------------------------------
    bool XdgRemoteDesktop::NotifyKeyboardKeysym(uint32_t keysym, bool pressed)
    {
        if (!m_pDBus || !m_pDBus->GetBus() || m_SessionHandle.empty())
            return false;

        sd_bus* bus = m_pDBus->GetBus();

        sd_bus_message* msg = nullptr;
        int r = sd_bus_message_new_method_call(bus, &msg,
            PORTAL_DEST, PORTAL_PATH, RD_IFACE,
            XDG_PORTAL_NOTIFYKEYBOARD_METHOD);
        if (r < 0) return false;

        // Session handle
        sd_bus_message_append(msg, "o", m_SessionHandle.c_str());

        // Empty options dict
        sd_bus_message_open_container(msg, 'a', "{sv}");
        sd_bus_message_close_container(msg);

        // Keysym (int32) and state (uint32: 1=pressed, 0=released)
        sd_bus_message_append(msg, "i", static_cast<int32_t>(keysym));
        sd_bus_message_append(msg, "u", pressed ? 1u : 0u);

        sd_bus_error error = SD_BUS_ERROR_NULL;
        sd_bus_message* reply = nullptr;
        r = sd_bus_call(bus, msg, 0, &error, &reply);
        sd_bus_message_unref(msg);
        if (reply) sd_bus_message_unref(reply);
        sd_bus_error_free(&error);

        return r >= 0;
    }

    // -------------------------------------------------------------------------
    // NotifyPointerButton — pointer button press/release
    // -------------------------------------------------------------------------
    bool XdgRemoteDesktop::NotifyPointerButton(int32_t button, bool pressed)
    {
        if (!m_pDBus || !m_pDBus->GetBus() || m_SessionHandle.empty())
            return false;

        sd_bus* bus = m_pDBus->GetBus();

        sd_bus_message* msg = nullptr;
        int r = sd_bus_message_new_method_call(bus, &msg,
            PORTAL_DEST, PORTAL_PATH, RD_IFACE,
            "NotifyPointerButton");
        if (r < 0) return false;

        sd_bus_message_append(msg, "o", m_SessionHandle.c_str());
        sd_bus_message_open_container(msg, 'a', "{sv}");
        sd_bus_message_close_container(msg);
        sd_bus_message_append(msg, "i", button);
        sd_bus_message_append(msg, "u", pressed ? 1u : 0u);

        sd_bus_error error = SD_BUS_ERROR_NULL;
        sd_bus_message* reply = nullptr;
        r = sd_bus_call(bus, msg, 0, &error, &reply);
        sd_bus_message_unref(msg);
        if (reply) sd_bus_message_unref(reply);
        sd_bus_error_free(&error);

        return r >= 0;
    }

    // -------------------------------------------------------------------------
    // NotifyPointerAxis — scroll wheel events
    // -------------------------------------------------------------------------
    bool XdgRemoteDesktop::NotifyPointerAxis(double dx, double dy)
    {
        if (!m_pDBus || !m_pDBus->GetBus() || m_SessionHandle.empty())
            return false;

        sd_bus* bus = m_pDBus->GetBus();

        sd_bus_message* msg = nullptr;
        int r = sd_bus_message_new_method_call(bus, &msg,
            PORTAL_DEST, PORTAL_PATH, RD_IFACE,
            "NotifyPointerAxis");
        if (r < 0) return false;

        sd_bus_message_append(msg, "o", m_SessionHandle.c_str());
        sd_bus_message_open_container(msg, 'a', "{sv}");
        sd_bus_message_close_container(msg);
        sd_bus_message_append(msg, "d", dx);
        sd_bus_message_append(msg, "d", dy);

        sd_bus_error error = SD_BUS_ERROR_NULL;
        sd_bus_message* reply = nullptr;
        r = sd_bus_call(bus, msg, 0, &error, &reply);
        sd_bus_message_unref(msg);
        if (reply) sd_bus_message_unref(reply);
        sd_bus_error_free(&error);

        return r >= 0;
    }

} // namespace nsdk::ctls

#endif

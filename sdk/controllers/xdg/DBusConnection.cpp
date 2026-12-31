/*
 * NimbusStream SDK — D-Bus Connection Wrapper Implementation
 * AMD ref: controllers/xdg/DBusConnection.cpp
 * Namespace: nsdk::ctls
 *
 * Full implementation with:
 *   - Initialize/Terminate with proper bus lifecycle
 *   - CreateSlot for signal matching with match_signal_cb callback
 *   - CreateMessage for method call construction
 *   - CallBus with proper error handling and reply management
 *   - GetUniqueName for bus identity
 *   - GetSDBus/GetBus accessors
 *   - Process for event loop integration (sd_bus_process)
 *   - WaitForEvents with timeout (sd_bus_wait)
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#if defined(__linux__) && !defined(__ANDROID__)

#include "DBusConnection.h"
#include <cstdarg>
#include <cerrno>

namespace nsdk::ctls
{
    // =========================================================================
    // Constructor / Destructor
    // =========================================================================
    DBusConnection::DBusConnection(BusType type) : m_Type(type) {}

    DBusConnection::~DBusConnection() { Terminate(); }

    // =========================================================================
    // Initialize — open D-Bus connection
    // AMD: loads SDBusImportTable, then opens system or user bus
    // =========================================================================
    bool DBusConnection::Initialize()
    {
        if (m_pBus != nullptr)
        {
            // Already initialized — terminate first
            Terminate();
        }

        int r = (m_Type == BusType::USER)
            ? sd_bus_open_user(&m_pBus)
            : sd_bus_open_system(&m_pBus);

        if (r < 0 || m_pBus == nullptr)
        {
            m_pBus = nullptr;
            return false;
        }

        return true;
    }

    // =========================================================================
    // Terminate — close and unref D-Bus connection
    // AMD: uses m_sd.m_pSDB_Unref
    // =========================================================================
    void DBusConnection::Terminate()
    {
        if (m_pBus != nullptr)
        {
            sd_bus_flush_close_unref(m_pBus);
            m_pBus = nullptr;
        }
    }

    // =========================================================================
    // GetUniqueName — get the unique bus name for this connection
    // AMD: calls m_sd.m_pSDB_Get_Unique_Name
    // =========================================================================
    bool DBusConnection::GetUniqueName(std::string& name) const
    {
        if (!m_pBus) return false;
        const char* unique = nullptr;
        int r = sd_bus_get_unique_name(m_pBus, &unique);
        if (r >= 0 && unique != nullptr)
        {
            name = unique;
            return true;
        }
        return false;
    }

    // =========================================================================
    // CallMethod — call a D-Bus method with variadic arguments
    // =========================================================================
    int DBusConnection::CallMethod(const char* dest, const char* path, const char* iface,
                                   const char* member, sd_bus_message** reply, const char* types, ...)
    {
        if (!m_pBus) return -ENOTCONN;
        sd_bus_error error = SD_BUS_ERROR_NULL;
        va_list ap;
        va_start(ap, types);
        int r = sd_bus_call_method(m_pBus, dest, path, iface, member, &error, reply, types);
        va_end(ap);
        sd_bus_error_free(&error);
        return r;
    }

    // =========================================================================
    // CallBus — call a D-Bus method with pre-built message and error handling
    // AMD: CallBus(request, reply, error) with proper error propagation
    // Returns true on success, false on failure with error details in sd_bus_error
    // =========================================================================
    bool DBusConnection::CallBus(sd_bus_message* request, sd_bus_message** reply, sd_bus_error* error)
    {
        if (!m_pBus || !request) return false;

        sd_bus_error localError = SD_BUS_ERROR_NULL;
        sd_bus_error* pError = (error != nullptr) ? error : &localError;

        sd_bus_message* pReply = nullptr;
        int r = sd_bus_call(m_pBus, request, 0, pError, &pReply);

        if (reply != nullptr)
        {
            *reply = pReply;
        }
        else if (pReply != nullptr)
        {
            sd_bus_message_unref(pReply);
        }

        if (error == nullptr)
        {
            sd_bus_error_free(&localError);
        }

        return r >= 0;
    }

    // =========================================================================
    // CreateMessage — create a new method call message
    // AMD: CreateMessage(dest, path, iface, member, message)
    // =========================================================================
    int DBusConnection::CreateMessage(const char* dest, const char* path, const char* iface,
                                      const char* member, sd_bus_message** msg)
    {
        if (!m_pBus) return -ENOTCONN;
        return sd_bus_message_new_method_call(m_pBus, msg, dest, path, iface, member);
    }

    // =========================================================================
    // match_signal_cb — static callback for signal matching slots
    // AMD: static callback that forwards to SDBusSlotPtr::OnSlotTriggered
    // =========================================================================
    static int match_signal_cb(sd_bus_message* pMessage, void* pUserData, sd_bus_error* /*error*/)
    {
        if (pUserData != nullptr && pMessage != nullptr)
        {
            auto* callback = static_cast<DBusConnection::SlotCallback*>(pUserData);
            callback->OnSignalReceived(pMessage);
        }
        return 0;
    }

    // =========================================================================
    // CreateSlot — create a signal matching slot with callback
    // AMD: CreateSlot(path, iface, member, slot) sets up match_signal_cb
    // =========================================================================
    bool DBusConnection::CreateSlot(const char* path, const char* iface, const char* member,
                                    sd_bus_slot** slot, SlotCallback* callback)
    {
        if (!m_pBus) return false;

        int r = sd_bus_match_signal(
            m_pBus,
            slot,
            nullptr,    // sender (null = any)
            path,
            iface,
            member,
            match_signal_cb,
            callback
        );

        return r >= 0;
    }

    // =========================================================================
    // Process — process pending D-Bus events (non-blocking)
    // Used for event loop integration
    // =========================================================================
    int DBusConnection::Process()
    {
        if (!m_pBus) return -ENOTCONN;
        return sd_bus_process(m_pBus, nullptr);
    }

    // =========================================================================
    // WaitForEvents — wait for D-Bus events with timeout
    // timeout_usec: microseconds to wait, 0 = non-blocking, -1 = infinite
    // =========================================================================
    int DBusConnection::WaitForEvents(int64_t timeout_usec)
    {
        if (!m_pBus) return -ENOTCONN;
        return sd_bus_wait(m_pBus, static_cast<uint64_t>(timeout_usec));
    }

} // namespace nsdk::ctls

#endif

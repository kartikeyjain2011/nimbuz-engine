/*
 * NimbusStream SDK — D-Bus Connection Wrapper
 * AMD ref: controllers/xdg/DBusConnection.h (ssdk::ctls::DBusConnection)
 * Namespace: nsdk::ctls
 *
 * Wraps sd_bus connection lifecycle for XDG Desktop Portal communication.
 * Includes signal slot creation, method call building, and event processing.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#if defined(__linux__) && !defined(__ANDROID__)

#include <systemd/sd-bus.h>
#include <string>
#include <memory>
#include <cstdint>

namespace nsdk::ctls
{
    class DBusConnection
    {
    public:
        enum class BusType { SYSTEM, USER };

        // Callback interface for signal slots (AMD: SDBusSlotPtr pattern)
        class SlotCallback
        {
        public:
            virtual ~SlotCallback() = default;
            virtual void OnSignalReceived(sd_bus_message* pMessage) = 0;
        };

        explicit DBusConnection(BusType type);
        ~DBusConnection();

        bool Initialize();
        void Terminate();

        // Bus identity
        bool GetUniqueName(std::string& name) const;
        sd_bus* GetBus() const { return m_pBus; }

        // Method calls
        int CallMethod(const char* dest, const char* path, const char* iface,
                       const char* member, sd_bus_message** reply, const char* types, ...);

        // Pre-built message call with error handling (AMD: CallBus)
        bool CallBus(sd_bus_message* request, sd_bus_message** reply, sd_bus_error* error);

        // Message construction
        int CreateMessage(const char* dest, const char* path, const char* iface,
                          const char* member, sd_bus_message** msg);

        // Signal slot creation (AMD: CreateSlot with match_signal_cb)
        bool CreateSlot(const char* path, const char* iface, const char* member,
                        sd_bus_slot** slot, SlotCallback* callback);

        // Event loop integration
        int Process();
        int WaitForEvents(int64_t timeout_usec);

    private:
        sd_bus*     m_pBus = nullptr;
        BusType     m_Type;
    };

} // namespace nsdk::ctls

#endif

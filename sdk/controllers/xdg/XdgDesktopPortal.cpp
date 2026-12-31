/*
 * NimbusStream SDK — XDG Desktop Portal Implementation
 * AMD ref: controllers/xdg/XDGDesktopPortal.cpp
 * Namespace: nsdk::ctls
 *
 * High-level XDG Desktop Portal interface for Wayland input injection.
 * Manages the D-Bus connection and RemoteDesktop portal session lifecycle.
 *
 * AMD's XDGDesktopPortal has:
 *   - Constructor: create DBusConnection(USER bus)
 *   - Initialize: reset AbortController, initialize D-Bus, initialize
 *     XDGRDPortalConnection, call InitializeXDGDRDBus
 *   - InitializeXDGDRDBus: query AvailableDeviceTypes, CreateSession,
 *     SelectDevices(SOURCE_TYPE_POINTER), Start with AbortController
 *   - NotifyPointerMotion: forward relative dx/dy to portal
 *   - NotifyPointerMotionAbsolute: normalize screen coords to [0,1],
 *     forward to portal
 *   - SetScreenResolution: store for absolute coordinate normalization
 *   - GetScreenResolutionFromXDG: placeholder for querying resolution
 *   - Terminate: cancel AbortController (interrupts Start if waiting),
 *     terminate portal connection and D-Bus
 *   - Thread-safe with AMFLock
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#if defined(__linux__) && !defined(__ANDROID__)

#include "XdgDesktopPortal.h"
#include <cstdio>

namespace nsdk::ctls
{
    // -------------------------------------------------------------------------
    // Constructor — create D-Bus connection to user session bus
    // -------------------------------------------------------------------------
    XdgDesktopPortal::XdgDesktopPortal()
        : m_dbus(DBusConnection::BusType::USER)
    {
    }

    XdgDesktopPortal::~XdgDesktopPortal()
    {
        Terminate();
    }

    // -------------------------------------------------------------------------
    // Initialize — full portal session setup
    // AMD: reset abort controller, init D-Bus, init portal, then
    // query device types → create session → select devices → start
    // -------------------------------------------------------------------------
    bool XdgDesktopPortal::Initialize()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Mutex);

        // Initialize D-Bus connection
        if (!m_dbus.Initialize())
        {
            fprintf(stderr, "XdgDesktopPortal: Failed to initialize D-Bus connection\n");
            return false;
        }

        // Initialize RemoteDesktop portal connection
        if (!m_remoteDesktop.Initialize(&m_dbus))
        {
            fprintf(stderr, "XdgDesktopPortal: Failed to initialize RemoteDesktop portal\n");
            m_dbus.Terminate();
            return false;
        }

        // Query available device types (informational)
        uint32_t availableTypes = 0;
        if (m_remoteDesktop.GetAvailableDeviceTypes(availableTypes))
        {
            fprintf(stderr, "XdgDesktopPortal: Available device types: %u\n", availableTypes);
        }

        // Create portal session
        if (!m_remoteDesktop.CreateSession())
        {
            fprintf(stderr, "XdgDesktopPortal: Failed to create RemoteDesktop session\n");
            m_remoteDesktop.Terminate();
            m_dbus.Terminate();
            return false;
        }

        // Select devices — request pointer and keyboard access
        if (!m_remoteDesktop.SelectDevices(
                XdgRemoteDesktop::SOURCE_KEYBOARD | XdgRemoteDesktop::SOURCE_POINTER))
        {
            fprintf(stderr, "XdgDesktopPortal: Failed to select devices\n");
            m_remoteDesktop.Terminate();
            m_dbus.Terminate();
            return false;
        }

        // Start the session — may prompt user for permission
        // AMD passes AbortController for cancellation during user prompt
        if (!m_remoteDesktop.Start())
        {
            fprintf(stderr, "XdgDesktopPortal: Failed to start RemoteDesktop session\n");
            m_remoteDesktop.Terminate();
            m_dbus.Terminate();
            return false;
        }

        m_bInitialized = true;
        fprintf(stderr, "XdgDesktopPortal: Initialized successfully\n");
        return true;
    }

    // -------------------------------------------------------------------------
    // Terminate — clean up portal session and D-Bus connection
    // AMD: cancel AbortController first (interrupts Start if waiting),
    // then terminate portal and D-Bus under lock
    // -------------------------------------------------------------------------
    void XdgDesktopPortal::Terminate()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Mutex);

        if (m_bInitialized)
        {
            fprintf(stderr, "XdgDesktopPortal: Terminating\n");
        }

        m_remoteDesktop.Terminate();
        m_dbus.Terminate();
        m_bInitialized = false;
    }

    // -------------------------------------------------------------------------
    // NotifyPointerMotion — relative pointer movement
    // AMD forwards dx/dy directly to portal
    // -------------------------------------------------------------------------
    bool XdgDesktopPortal::NotifyPointerMotion(int dx, int dy)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Mutex);
        if (!m_bInitialized) return false;

        return m_remoteDesktop.NotifyPointerMotion(
            static_cast<double>(dx),
            static_cast<double>(dy)
        );
    }

    // -------------------------------------------------------------------------
    // NotifyPointerMotionAbsolute — absolute pointer positioning
    // AMD normalizes screen coordinates to [0,1] using stored resolution
    // -------------------------------------------------------------------------
    bool XdgDesktopPortal::NotifyPointerMotionAbsolute(int x, int y)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Mutex);
        if (!m_bInitialized) return false;

        if (m_ScreenResolution.width <= 0 || m_ScreenResolution.height <= 0)
            return false;

        double normX = static_cast<double>(x) / static_cast<double>(m_ScreenResolution.width);
        double normY = static_cast<double>(y) / static_cast<double>(m_ScreenResolution.height);

        return m_remoteDesktop.NotifyPointerMotionAbsolute(normX, normY);
    }

    // -------------------------------------------------------------------------
    // NotifyPointerButton — pointer button press/release
    // -------------------------------------------------------------------------
    bool XdgDesktopPortal::NotifyPointerButton(int32_t button, bool pressed)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Mutex);
        if (!m_bInitialized) return false;

        return m_remoteDesktop.NotifyPointerButton(button, pressed);
    }

    // -------------------------------------------------------------------------
    // NotifyPointerAxis — scroll wheel events
    // -------------------------------------------------------------------------
    bool XdgDesktopPortal::NotifyPointerAxis(double dx, double dy)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Mutex);
        if (!m_bInitialized) return false;

        return m_remoteDesktop.NotifyPointerAxis(dx, dy);
    }

    // -------------------------------------------------------------------------
    // NotifyKeyboardKeysym — keyboard key press/release
    // -------------------------------------------------------------------------
    bool XdgDesktopPortal::NotifyKeyboardKeysym(uint32_t keysym, bool pressed)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Mutex);
        if (!m_bInitialized) return false;

        return m_remoteDesktop.NotifyKeyboardKeysym(keysym, pressed);
    }

    // -------------------------------------------------------------------------
    // SetScreenResolution — store for absolute coordinate normalization
    // AMD: m_SrceenResolution = srceenResolution
    // -------------------------------------------------------------------------
    void XdgDesktopPortal::SetScreenResolution(int32_t width, int32_t height)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Mutex);
        m_ScreenResolution = {width, height};
    }

    // -------------------------------------------------------------------------
    // GetScreenResolution — query current screen resolution
    // AMD has a placeholder GetScreenResolutionFromXDG (TODO)
    // -------------------------------------------------------------------------
    Size XdgDesktopPortal::GetScreenResolution() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Mutex);
        return m_ScreenResolution;
    }

    // -------------------------------------------------------------------------
    // IsInitialized — check if portal session is active
    // -------------------------------------------------------------------------
    bool XdgDesktopPortal::IsInitialized() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Mutex);
        return m_bInitialized;
    }

} // namespace nsdk::ctls

#endif

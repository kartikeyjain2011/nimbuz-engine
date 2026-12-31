/*
 * NimbusStream SDK - Virtual Display configuration (Windows)
 * Namespace: nsdk::video
 *
 * Enterprise virtual-display preparation for the streaming host, modelled on
 * Sunshine's Windows display handling (.sunshine-ref + LizardByte/libdisplaydevice):
 * the streaming host, running IN the interactive session, makes the Virtual
 * Display Driver (VDD / "Virtual Display Driver" / MttVDD) the PRIMARY display at
 * the streaming resolution & refresh rate, so DXGI Desktop Duplication captures
 * the VDD output (not the 1024x768 Microsoft Basic Display fallback).
 *
 * WHY in the SDK (not a logon scheduled task): display-topology APIs are
 * per-session and only work in the interactive desktop session. The nimbus-stream
 * server runs IN that session (DXGI Desktop Duplication requires it - see
 * amd-sdk-1to1-audit.md), so the correct, deterministic place to set the display
 * is the server's own startup, every session, NOT a logon task. This also makes
 * the resolution match the negotiated stream resolution dynamically.
 *
 * Mechanism (Win32 GDI, documented + verified persisting across reboot):
 *   1. EnumDisplayDevices -> find the GDI device (\\.\DISPLAYx) whose adapter is
 *      the Virtual Display Driver.
 *   2. EnumDisplaySettings(ENUM_CURRENT_SETTINGS) -> seed a DEVMODE.
 *   3. ChangeDisplaySettingsEx(vdd, &dm, CDS_SET_PRIMARY|CDS_UPDATEREGISTRY|CDS_NORESET)
 *      with the target WxH@Hz at position (0,0).
 *   4. ChangeDisplaySettingsEx(NULL, NULL, 0) -> commit the global change.
 *   CDS_UPDATEREGISTRY persists the topology to
 *   HKLM\SYSTEM\CurrentControlSet\Control\GraphicsDrivers so it survives reboot
 *   and bakes into the golden image (verified via SetDisplayConfig docs:
 *   "The display config is kept ... even when the system is rebooted.").
 *
 * The CCD API (SetDisplayConfig + SDC_SAVE_TO_DATABASE) is the modern alternative
 * used by libdisplaydevice; ChangeDisplaySettingsEx is the classic, simpler path
 * and is sufficient for single-VDD set-primary. Kept here for clarity and parity
 * with the validated infrastructure/windows-golden/set-vdd-primary helper.
 *
 * Idempotent + safe: if no VDD is found it returns false WITHOUT changing the
 * current topology (never black-screens the desktop).
 *
 * Requires: user32.lib (linked in sdk/CMakeLists.txt).
 *
 * MIT License - Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32

#include "sdk/video/StreamModePolicy.h"

#include <cstdint>
#include <string>
#include <vector>

namespace nsdk::video
{
    class VirtualDisplayConfig
    {
    public:
        // Make the Virtual Display Driver the primary display at WxH@Hz and persist.
        // @return true if the VDD was found and the mode/primary change was applied.
        static bool SetVirtualDisplayPrimary(uint32_t width, uint32_t height, uint32_t refreshHz);

        // Switch the attached VDD to the refresh rate that carries `fps` evenly at
        // its current resolution (PickRefresh in StreamModePolicy.h).
        // Topology and advanced-color (HDR) state are left untouched, and the
        // change is not persisted to the registry.
        // @return refresh rate in force afterwards; 0 if the VDD is not attached.
        static uint32_t SetVirtualDisplayRefresh(uint32_t fps);

        // Switch the attached VDD to WxH at the refresh rate that carries `fps`
        // evenly there. Same session-only change as
        // SetVirtualDisplayRefresh; topology and HDR state are untouched.
        // @return true if the VDD now runs at WxH; refreshHz receives the rate.
        static bool SetVirtualDisplayMode(uint32_t width, uint32_t height, uint32_t fps,
                                          uint32_t& refreshHz);

        // Sizes the attached VDD offers with the top refresh of each, smallest
        // first; empty if it is not attached.
        static std::vector<DisplayMode> ListVirtualDisplayModes();

        // Keep the VDD at the size and refresh last set by the calls above: when a
        // game or a Windows setting changes it, change it back. A program that
        // keeps fighting the lock is left alone for a while (the stream then fits
        // its picture into the frame), so the display never flickers endlessly.
        // Start once, after the first SetVirtualDisplayMode; safe to call Stop twice.
        static void StartModeLock();
        static void StopModeLock();

        // Turn HDR on or off for the attached VDD. Windows remembers it per monitor.
        // Leave it off for SDR streams: a game would render HDR highlights that
        // are then clipped to white.
        // @return true if the VDD is in the requested state afterwards.
        static bool SetVirtualDisplayHdr(bool enable);

        // Refresh rate the VDD is running at; 0 if it is not attached.
        static uint32_t GetVirtualDisplayRefresh();

        // True if a Virtual Display Driver adapter is present in the GDI device list.
        static bool IsVirtualDisplayPresent();

        // GDI device name (\\.\DISPLAYx) of the VDD, or "" if not found. For logging.
        static std::string GetVirtualDisplayDeviceName();

    private:
        // Bodies of the calls above; they run on the desktop that has input.
        static bool ApplyVirtualDisplayPrimary(uint32_t width, uint32_t height, uint32_t refreshHz);
        static bool ApplyVirtualDisplayHdr(bool enable);
        static uint32_t ApplyVirtualDisplayRefresh(uint32_t fps);
        static bool ApplyVirtualDisplayMode(uint32_t width, uint32_t height, uint32_t fps,
                                            uint32_t& refreshHz);
    };

} // namespace nsdk::video

#endif // _WIN32

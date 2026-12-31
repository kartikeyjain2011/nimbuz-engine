// SPDX-License-Identifier: GPL-3.0-only
// Parts of this file come from Sunshine (https://github.com/LizardByte/Sunshine),
// Copyright (c) LizardByte and the Sunshine contributors, GPL-3.0-only.
// Changed for the Nimbuz streaming engine by NimbusPlay, 2025-2026.
// This notice goes before any other licence note in this file.

/*
 * NimbusStream SDK - Virtual Display configuration (Windows Implementation)
 * Namespace: nsdk::video
 *
 * Makes the Virtual Display Driver the primary display at the streaming
 * resolution so DXGI Desktop Duplication captures it.
 *
 * Enterprise approach (Windows 7+): SetDisplayConfig + QueryDisplayConfig.
 * Per Microsoft docs:
 *   SetDisplayConfig modifies topology, source and target modes in the current session.
 *   SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_ALLOW_CHANGES | SDC_FORCE_MODE_ENUMERATION
 *   gives the driver a chance to update its GDI mode list and apply any target resolution,
 *   including resolutions not in the initial IddCx mode list.
 *
 * References (verified):
 *   SetDisplayConfig    learn.microsoft.com/windows/win32/api/winuser/nf-winuser-setdisplayconfig
 *   QueryDisplayConfig  learn.microsoft.com/windows/win32/api/winuser/nf-winuser-querydisplayconfig
 *   DISPLAYCONFIG_*     learn.microsoft.com/windows/win32/api/wingdi/
 *   VDD IddCx modeline limit (buffer overflow >90): github.com/VirtualDrivers/Virtual-Display-Driver/issues/355
 *
 * Requires: user32.lib (linked in sdk/CMakeLists.txt).
 * MIT License - Copyright (c) 2025 NimbusPlay
 */

#ifdef _WIN32

#include "VirtualDisplayConfig.h"
#include "sdk/video/DisplayConfigWin.h"
#include "transports/transport-nimbus/NLog.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>
#include <string>
#include <algorithm>

namespace
{
    constexpr const char* LOG_TAG = "VirtualDisplayConfig";

    // Mode lock. g_modeMutex covers the server's own mode changes too, so the lock
    // never sees one half done and undoes it.
    struct LockedMode { uint32_t width = 0, height = 0, hz = 0; };
    std::mutex              g_modeMutex;
    LockedMode              g_lockedMode;
    std::mutex              g_lockThreadMutex;
    std::condition_variable g_lockWake;
    std::thread             g_lockThread;
    bool                    g_lockStop = false;

    constexpr auto kLockPoll = std::chrono::milliseconds(250);
    // A mode must differ this many polls in a row: games pass through short-lived
    // modes while they start, and Windows restores the desktop when they exit.
    constexpr int  kLockMismatchPolls = 3;
    constexpr int  kLockMaxRestores = 3;
    constexpr auto kLockWindow  = std::chrono::seconds(20);
    constexpr auto kLockBackoff = std::chrono::seconds(60);

    // Substrings that identify the Virtual Display Driver adapter or monitor.
    bool IsVddAdapter(const wchar_t* s)
    {
        if (!s) return false;
        std::wstring ws = s;
        return ws.find(L"Virtual Display Driver") != std::wstring::npos
            || ws.find(L"MttVDD")                 != std::wstring::npos
            || ws.find(L"IddSample")              != std::wstring::npos
            || ws.find(L"Idd Sample")             != std::wstring::npos;
    }

    std::string ToUtf8(const wchar_t* w)
    {
        if (!w) return {};
        int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
        if (n <= 0) return {};
        std::string s(static_cast<size_t>(n - 1), '\0');
        WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
        return s;
    }

    void SortUnique(std::vector<uint32_t>& values)
    {
        std::sort(values.begin(), values.end());
        values.erase(std::unique(values.begin(), values.end()), values.end());
    }

    // Refresh rates offered at one size and depth (vdd_settings.xml), lowest first.
    // 0 and 1 mean "hardware default" and are not real modes.
    std::vector<uint32_t> RatesAt(const std::wstring& dev, DWORD width, DWORD height, DWORD bitsPerPixel)
    {
        std::vector<uint32_t> rates;
        DEVMODEW mode = {};
        mode.dmSize = sizeof(mode);
        for (DWORD i = 0; EnumDisplaySettingsW(dev.c_str(), i, &mode); ++i)
        {
            if (mode.dmPelsWidth == width && mode.dmPelsHeight == height &&
                mode.dmBitsPerPel == bitsPerPixel && mode.dmDisplayFrequency > 1)
                rates.push_back(mode.dmDisplayFrequency);
            mode = {};
            mode.dmSize = sizeof(mode);
        }
        SortUnique(rates);
        return rates;
    }

    // EnumDisplayDevices two-level lookup (adapter + monitor child).
    // IddCx indirect displays surface the driver name on the MONITOR child, not the adapter.
    bool FindVddDevice(std::wstring& outName, std::wstring& outString, bool& outAttached)
    {
        DISPLAY_DEVICEW a = {}; a.cb = sizeof(a);
        for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &a, 0); ++i)
        {
            bool attached = (a.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) != 0;
            bool match    = IsVddAdapter(a.DeviceString);
            std::wstring monStr;
            if (!match)
            {
                DISPLAY_DEVICEW m = {}; m.cb = sizeof(m);
                if (EnumDisplayDevicesW(a.DeviceName, 0, &m, 0))
                {
                    monStr = m.DeviceString;
                    if (IsVddAdapter(m.DeviceString)) match = true;
                }
            }
            if (match)
            {
                outName     = a.DeviceName;
                outString   = monStr.empty() ? a.DeviceString : monStr;
                outAttached = attached;
                return true;
            }
            a = {}; a.cb = sizeof(a);
        }
        return false;
    }

    // Log all GDI adapters — called on failure to make the issue actionable.
    void DumpDisplayDevices()
    {
        DISPLAY_DEVICEW a = {}; a.cb = sizeof(a);
        NLog::Info(LOG_TAG, "--- GDI display enumeration (server session) ---");
        for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &a, 0); ++i)
        {
            DISPLAY_DEVICEW m = {}; m.cb = sizeof(m);
            bool hm = EnumDisplayDevicesW(a.DeviceName, 0, &m, 0);
            NLog::Info(LOG_TAG,
                "  [%lu] %s adapter='%s' monitor='%s' attached=%d primary=%d",
                i, ToUtf8(a.DeviceName).c_str(), ToUtf8(a.DeviceString).c_str(),
                hm ? ToUtf8(m.DeviceString).c_str() : "(none)",
                (a.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) ? 1 : 0,
                (a.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) ? 1 : 0);
            a = {}; a.cb = sizeof(a);
        }
        NLog::Info(LOG_TAG, "--- end GDI display enumeration ---");
    }

    // Microsoft does not document when a topology set by SetDisplayConfig becomes
    // visible to enumeration, so confirm it (up to 2 s) before capture init.
    void WaitForPrimary(const std::wstring& gdiDevice)
    {
        for (int i = 0; i < 20; ++i)
        {
            if (nsdk::video::win::IsPrimaryDisplay(gdiDevice)) return;
            Sleep(100);
        }
        NLog::Warning(LOG_TAG, "%s is not reported as primary after 2 s; continuing",
                      ToUtf8(gdiDevice.c_str()).c_str());
    }

    // wingdi.h declares these only for NTDDI_WIN11_GA targets, newer than this
    // project's; layouts are from the Windows SDK 10.0.26100 header.
    constexpr auto kGetAdvancedColorInfo2 = static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(15);
    constexpr auto kSetHdrState           = static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(16);
    struct AdvancedColorInfo2
    {
        DISPLAYCONFIG_DEVICE_INFO_HEADER header;
        UINT32                           value;          // bit 4 HDR supported, bit 5 HDR user-enabled
        DISPLAYCONFIG_COLOR_ENCODING     colorEncoding;
        UINT32                           bitsPerColorChannel;
        UINT32                           activeColorMode; // 0 SDR, 1 WCG, 2 HDR
    };
    struct SetHdrState
    {
        DISPLAYCONFIG_DEVICE_INFO_HEADER header;
        UINT32                           value;          // bit 0 enable HDR
    };

    template <typename T>
    T MakeDeviceInfo(DISPLAYCONFIG_DEVICE_INFO_TYPE type, const DISPLAYCONFIG_PATH_TARGET_INFO& target)
    {
        T info = {};
        info.header.type = type;
        info.header.size = sizeof(T);
        info.header.adapterId = target.adapterId;
        info.header.id = target.id;
        return info;
    }

    // Active path whose source is this GDI device.
    bool FindActiveTarget(const std::wstring& gdiDevice, DISPLAYCONFIG_PATH_TARGET_INFO& target)
    {
        UINT32 pathCount = 0, modeCount = 0;
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS) return false;
        std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
        if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(),
                               nullptr) != ERROR_SUCCESS) return false;
        for (UINT32 i = 0; i < pathCount; ++i)
        {
            DISPLAYCONFIG_SOURCE_DEVICE_NAME source = {};
            source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
            source.header.size = sizeof(source);
            source.header.adapterId = paths[i].sourceInfo.adapterId;
            source.header.id = paths[i].sourceInfo.id;
            if (DisplayConfigGetDeviceInfo(&source.header) == ERROR_SUCCESS &&
                gdiDevice == source.viewGdiDeviceName)
            {
                target = paths[i].targetInfo;
                return true;
            }
        }
        return false;
    }

    // Windows 11 24H2 separates HDR from automatic color management; older
    // versions only have the combined advanced-color switch.
    bool ReadHdr(const DISPLAYCONFIG_PATH_TARGET_INFO& target, bool& supported, bool& enabled, bool& separateHdr)
    {
        auto info2 = MakeDeviceInfo<AdvancedColorInfo2>(kGetAdvancedColorInfo2, target);
        separateHdr = DisplayConfigGetDeviceInfo(&info2.header) == ERROR_SUCCESS;
        if (separateHdr)
        {
            supported = (info2.value & (1u << 4)) != 0;
            enabled   = (info2.value & (1u << 5)) != 0 || info2.activeColorMode == 2;
            return true;
        }
        auto info = MakeDeviceInfo<DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO>(
            DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO, target);
        if (DisplayConfigGetDeviceInfo(&info.header) != ERROR_SUCCESS) return false;
        supported = info.advancedColorSupported != 0;
        enabled   = info.advancedColorEnabled != 0;
        return true;
    }

    // CCD calls fail with ERROR_ACCESS_DENIED unless the calling thread is on the
    // desktop that has input: at the sign-in or lock screen that is Winlogon, not
    // the Default desktop this process starts on. SetThreadDesktop is per thread
    // and refuses threads that own windows, so use a short-lived one.
    template <typename Fn>
    bool RunOnInputDesktop(Fn fn)
    {
        bool  result = false;
        HDESK inputDesktop = nullptr;
        std::thread worker([&]
        {
            HDESK desktop = OpenInputDesktop(DF_ALLOWOTHERACCOUNTHOOK, FALSE, GENERIC_ALL);
            if (desktop != nullptr && !SetThreadDesktop(desktop))
                NLog::Warning(LOG_TAG, "SetThreadDesktop failed (%lu)", GetLastError());
            result = fn();
            inputDesktop = desktop;
        });
        worker.join();
        // CloseDesktop fails while a thread is still attached.
        if (inputDesktop != nullptr) CloseDesktop(inputDesktop);
        return result;
    }

} // namespace (anonymous)

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // SetVirtualDisplayPrimary
    //
    // Enterprise path: SetDisplayConfig (Windows 7+, User32.lib)
    //   1. QueryDisplayConfig to enumerate active paths and find the VDD by GDI name.
    //   2. Build a DISPLAYCONFIG_TARGET_MODE entry at the requested W×H@Hz.
    //   3. Move the VDD path to position 0 (primary) in the path array.
    //   4. Apply with SDC_FORCE_MODE_ENUMERATION to update the driver's GDI mode list —
    //      this allows any resolution, not just those in the init modeline set.
    //
    // Fallback: ChangeDisplaySettingsEx (CDS_SET_PRIMARY) when the VDD is not yet
    //   in the active topology (e.g., just installed, not yet extended to desktop).
    // ─────────────────────────────────────────────────────────────────────────
    bool VirtualDisplayConfig::SetVirtualDisplayPrimary(uint32_t width, uint32_t height, uint32_t refreshHz)
    {
        return RunOnInputDesktop([=] { return ApplyVirtualDisplayPrimary(width, height, refreshHz); });
    }

    bool VirtualDisplayConfig::ApplyVirtualDisplayPrimary(uint32_t width, uint32_t height, uint32_t refreshHz)
    {
        std::wstring vddDevice, vddString;
        bool vddAttached = false;
        if (!FindVddDevice(vddDevice, vddString, vddAttached))
        {
            NLog::Warning(LOG_TAG,
                "Virtual Display Driver not found in GDI device list. "
                "Is the VDD installed and the IddCx monitor connected? "
                "Verify vdd_settings.xml has <=84 total modelines (resolutions*refresh_rates).");
            DumpDisplayDevices();
            return false;
        }
        NLog::Info(LOG_TAG, "VDD GDI device = %s (%s) attached=%d",
                   ToUtf8(vddDevice.c_str()).c_str(),
                   ToUtf8(vddString.c_str()).c_str(),
                   vddAttached ? 1 : 0);

        // ── Sunshine/libdisplaydevice 1:1 path (CCD supplied-config) ─────────
        // Two distinct cases, each with the documented CCD mechanism that works:
        //
        //  (A) VDD ALREADY ATTACHED (its IddCx monitor arrived and the desktop
        //      was auto-extended onto it): the VDD path is ALREADY active, so we
        //      DON'T re-activate it (QDC_ALL_PATHS supplied-config on an already
        //      active path is rejected with ERROR_INVALID_PARAMETER=87). Instead
        //      use the active-topology operations: MakeSoleDisplay deactivates the
        //      other heads, leaving the VDD as the sole (=primary) head; if that
        //      cannot collapse the topology, fall back to SetPrimaryDisplay which
        //      shifts the VDD source-origin to (0,0). Both are the proven
        //      libdisplaydevice active-path methods.
        //
        //  (B) VDD INACTIVE (monitor present but not extended): activate the
        //      inactive VDD path via QDC_ALL_PATHS | SDC_USE_SUPPLIED_DISPLAY_CONFIG
        //      and make it the sole active head atomically.
        //
        // The VDD's monitor friendly (EDID) name is the match key for inactive
        // paths (their GDI source name is not yet assigned).
        if (vddAttached)
        {
            if (win::MakeSoleDisplay(vddDevice) || win::SetPrimaryDisplay(vddDevice))
            {
                WaitForPrimary(vddDevice);
                NLog::Info(LOG_TAG,
                    "VDD (%s) made SOLE/PRIMARY via active-topology CCD "
                    "[target %ux%u@%u Hz]",
                    ToUtf8(vddDevice.c_str()).c_str(), width, height, refreshHz);
                return true;
            }
            NLog::Warning(LOG_TAG,
                "VDD is attached but could not be isolated as sole/primary "
                "(session may lack interactive console rights). Continuing.");
            DumpDisplayDevices();
            return false;
        }

        const std::vector<std::wstring> vddTargetNames = {
            L"Virtual Display", L"MTT", L"IddSample", L"Idd Sample",
            L"VDD", L"Generic PnP"  // VDD EDID often surfaces as a generic PnP monitor
        };

        std::wstring vddActiveGdi;
        if (win::ActivateSoleDisplayByTargetName(vddTargetNames, vddActiveGdi))
        {
            // When the VDD is the only active head it is, by definition, primary.
            // Best-effort: explicitly assert primary at (0,0) if we resolved its
            // GDI name (idempotent — returns true if already primary).
            if (!vddActiveGdi.empty())
            {
                win::SetPrimaryDisplay(vddActiveGdi);
                WaitForPrimary(vddActiveGdi);
            }

            NLog::Info(LOG_TAG,
                "VDD set as SOLE PRIMARY display via CCD supplied-config (gdi=%s) "
                "[target %ux%u@%u Hz — driver enumerates full mode list]",
                ToUtf8(vddActiveGdi.c_str()).c_str(), width, height, refreshHz);
            return true;
        }

        NLog::Warning(LOG_TAG,
            "ActivateSoleDisplayByTargetName failed — VDD could not be made the "
            "sole active display. Dumping GDI devices for diagnosis.");
        DumpDisplayDevices();
        return false;
    }

    uint32_t VirtualDisplayConfig::GetVirtualDisplayRefresh()
    {
        std::wstring dev, str;
        bool attached = false;
        if (!FindVddDevice(dev, str, attached) || !attached) return 0;

        DEVMODEW current = {};
        current.dmSize = sizeof(current);
        if (!EnumDisplaySettingsW(dev.c_str(), ENUM_CURRENT_SETTINGS, &current)) return 0;
        return current.dmDisplayFrequency;
    }

    uint32_t VirtualDisplayConfig::SetVirtualDisplayRefresh(uint32_t fps)
    {
        std::lock_guard<std::mutex> lock(g_modeMutex);
        const uint32_t hz = ApplyVirtualDisplayRefresh(fps);
        if (hz != 0 && g_lockedMode.width != 0) g_lockedMode.hz = hz;
        return hz;
    }

    bool VirtualDisplayConfig::SetVirtualDisplayMode(uint32_t width, uint32_t height, uint32_t fps,
                                                     uint32_t& refreshHz)
    {
        std::lock_guard<std::mutex> lock(g_modeMutex);
        const bool ok = ApplyVirtualDisplayMode(width, height, fps, refreshHz);
        if (ok) g_lockedMode = {width, height, refreshHz};
        return ok;
    }

    std::vector<DisplayMode> VirtualDisplayConfig::ListVirtualDisplayModes()
    {
        std::vector<DisplayMode> modes;
        std::wstring dev, str;
        bool attached = false;
        if (!FindVddDevice(dev, str, attached) || !attached) return modes;

        DEVMODEW mode = {};
        mode.dmSize = sizeof(mode);
        for (DWORD i = 0; EnumDisplaySettingsW(dev.c_str(), i, &mode); ++i)
        {
            if (mode.dmDisplayFrequency > 1)   // 0 and 1 mean "hardware default"
            {
                const auto known = std::find_if(modes.begin(), modes.end(), [&](const DisplayMode& m) {
                    return m.width == mode.dmPelsWidth && m.height == mode.dmPelsHeight;
                });
                DisplayMode& entry = known == modes.end()
                    ? modes.emplace_back(DisplayMode{mode.dmPelsWidth, mode.dmPelsHeight}) : *known;
                entry.rates.push_back(mode.dmDisplayFrequency);
            }
            mode = {};
            mode.dmSize = sizeof(mode);
        }
        for (DisplayMode& entry : modes)
        {
            SortUnique(entry.rates);
            entry.maxHz = entry.rates.back();
        }
        std::sort(modes.begin(), modes.end(), [](const DisplayMode& a, const DisplayMode& b) {
            const uint64_t pa = static_cast<uint64_t>(a.width) * a.height;
            const uint64_t pb = static_cast<uint64_t>(b.width) * b.height;
            return pa != pb ? pa < pb : a.width < b.width;
        });
        return modes;
    }

    void VirtualDisplayConfig::StartModeLock()
    {
        std::lock_guard<std::mutex> lock(g_lockThreadMutex);
        if (g_lockThread.joinable()) return;
        g_lockStop = false;
        g_lockThread = std::thread([]
        {
            using Clock = std::chrono::steady_clock;
            int mismatches = 0, restores = 0;
            Clock::time_point windowStart{}, pausedUntil{};
            std::unique_lock<std::mutex> wait(g_lockThreadMutex);
            while (!g_lockWake.wait_for(wait, kLockPoll, [] { return g_lockStop; }))
            {
                wait.unlock();
                {
                    std::lock_guard<std::mutex> mode(g_modeMutex);
                    std::wstring dev, str;
                    bool attached = false;
                    DEVMODEW now = {};
                    now.dmSize = sizeof(now);
                    const LockedMode want = g_lockedMode;
                    const bool changed = want.width != 0 && FindVddDevice(dev, str, attached) && attached &&
                        EnumDisplaySettingsW(dev.c_str(), ENUM_CURRENT_SETTINGS, &now) &&
                        (now.dmPelsWidth != want.width || now.dmPelsHeight != want.height ||
                         now.dmDisplayFrequency != want.hz);
                    mismatches = changed ? mismatches + 1 : 0;

                    const auto t = Clock::now();
                    if (mismatches >= kLockMismatchPolls && t >= pausedUntil)
                    {
                        mismatches = 0;
                        if (t - windowStart > kLockWindow) { windowStart = t; restores = 0; }
                        if (++restores > kLockMaxRestores)
                        {
                            pausedUntil = t + kLockBackoff;
                            NLog::Warning(LOG_TAG,
                                "Display lock: a program keeps setting %lux%lu@%lu; leaving it for %lld s",
                                now.dmPelsWidth, now.dmPelsHeight, now.dmDisplayFrequency,
                                static_cast<long long>(kLockBackoff.count()));
                        }
                        else
                        {
                            uint32_t hz = 0;
                            const bool ok = RunOnInputDesktop([&] {
                                return ApplyVirtualDisplayMode(want.width, want.height, want.hz, hz);
                            });
                            NLog::Info(LOG_TAG, "Display lock: %lux%lu@%lu set by a program, %s %ux%u@%u",
                                       now.dmPelsWidth, now.dmPelsHeight, now.dmDisplayFrequency,
                                       ok ? "restored" : "could not restore", want.width, want.height, want.hz);
                        }
                    }
                }
                wait.lock();
            }
        });
        NLog::Info(LOG_TAG, "Display lock on");
    }

    void VirtualDisplayConfig::StopModeLock()
    {
        std::thread worker;
        {
            std::lock_guard<std::mutex> lock(g_lockThreadMutex);
            g_lockStop = true;
            worker = std::move(g_lockThread);
        }
        g_lockWake.notify_all();
        if (worker.joinable()) worker.join();
    }

    uint32_t VirtualDisplayConfig::ApplyVirtualDisplayRefresh(uint32_t fps)
    {
        std::wstring dev, str;
        bool attached = false;
        if (!FindVddDevice(dev, str, attached) || !attached)
        {
            NLog::Warning(LOG_TAG, "Refresh change for %u fps skipped: VDD not attached", fps);
            return 0;
        }

        DEVMODEW current = {};
        current.dmSize = sizeof(current);
        if (!EnumDisplaySettingsW(dev.c_str(), ENUM_CURRENT_SETTINGS, &current)) return 0;

        const std::vector<uint32_t> rates =
            RatesAt(dev, current.dmPelsWidth, current.dmPelsHeight, current.dmBitsPerPel);

        std::string offered;
        for (uint32_t rate : rates)
            offered += (offered.empty() ? "" : ",") + std::to_string(rate);

        if (rates.empty())
        {
            NLog::Warning(LOG_TAG, "VDD reports no modes at %lux%lu; keeping %lu Hz",
                          current.dmPelsWidth, current.dmPelsHeight, current.dmDisplayFrequency);
            return current.dmDisplayFrequency;
        }

        const uint32_t chosen = nsdk::video::PickRefresh(rates, fps);

        if (chosen == current.dmDisplayFrequency)
        {
            NLog::Info(LOG_TAG, "VDD already at %u Hz for %u fps (offered: %s)",
                       chosen, fps, offered.c_str());
            return chosen;
        }

        DEVMODEW target = current;
        target.dmDisplayFrequency = chosen;
        target.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY;
        // Flags 0 = dynamic change for this session only. The server applies the
        // stream rate at every start, so nothing needs to survive a reboot.
        const LONG rc = ChangeDisplaySettingsExW(dev.c_str(), &target, nullptr, 0, nullptr);

        DEVMODEW after = {};
        after.dmSize = sizeof(after);
        const uint32_t inForce = EnumDisplaySettingsW(dev.c_str(), ENUM_CURRENT_SETTINGS, &after)
            ? after.dmDisplayFrequency : 0;

        if (rc == DISP_CHANGE_SUCCESSFUL)
        {
            NLog::Info(LOG_TAG, "VDD refresh %lu -> %u Hz at %lux%lu for %u fps (offered: %s)",
                       current.dmDisplayFrequency, inForce, current.dmPelsWidth,
                       current.dmPelsHeight, fps, offered.c_str());
        }
        else
        {
            NLog::Warning(LOG_TAG, "ChangeDisplaySettingsEx(%u Hz) failed rc=%ld; display stays at %u Hz",
                          chosen, rc, inForce);
        }
        return inForce;
    }

    bool VirtualDisplayConfig::ApplyVirtualDisplayMode(uint32_t width, uint32_t height, uint32_t fps,
                                                       uint32_t& refreshHz)
    {
        refreshHz = 0;
        std::wstring dev, str;
        bool attached = false;
        if (!FindVddDevice(dev, str, attached) || !attached)
        {
            NLog::Warning(LOG_TAG, "Mode change to %ux%u skipped: VDD not attached", width, height);
            return false;
        }

        DEVMODEW current = {};
        current.dmSize = sizeof(current);
        if (!EnumDisplaySettingsW(dev.c_str(), ENUM_CURRENT_SETTINGS, &current)) return false;

        const std::vector<uint32_t> rates = RatesAt(dev, width, height, current.dmBitsPerPel);
        if (rates.empty())
        {
            NLog::Warning(LOG_TAG, "VDD offers no %ux%u mode; staying at %lux%lu", width, height,
                          current.dmPelsWidth, current.dmPelsHeight);
            return false;
        }

        const uint32_t chosen = nsdk::video::PickRefresh(rates, fps);

        DEVMODEW target = current;
        target.dmPelsWidth = width;
        target.dmPelsHeight = height;
        target.dmDisplayFrequency = chosen;
        target.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY;
        const LONG rc = (width == current.dmPelsWidth && height == current.dmPelsHeight &&
                         chosen == current.dmDisplayFrequency)
            ? DISP_CHANGE_SUCCESSFUL
            : ChangeDisplaySettingsExW(dev.c_str(), &target, nullptr, 0, nullptr);

        DEVMODEW after = {};
        after.dmSize = sizeof(after);
        if (!EnumDisplaySettingsW(dev.c_str(), ENUM_CURRENT_SETTINGS, &after)) return false;
        refreshHz = after.dmDisplayFrequency;

        const bool ok = rc == DISP_CHANGE_SUCCESSFUL && after.dmPelsWidth == width && after.dmPelsHeight == height;
        if (ok)
            NLog::Info(LOG_TAG, "VDD mode %lux%lu@%lu -> %lux%lu@%lu Hz",
                       current.dmPelsWidth, current.dmPelsHeight, current.dmDisplayFrequency,
                       after.dmPelsWidth, after.dmPelsHeight, after.dmDisplayFrequency);
        else
            NLog::Warning(LOG_TAG, "ChangeDisplaySettingsEx(%ux%u@%u) failed rc=%ld; display is %lux%lu@%lu",
                          width, height, chosen, rc, after.dmPelsWidth, after.dmPelsHeight,
                          after.dmDisplayFrequency);
        return ok;
    }

    bool VirtualDisplayConfig::SetVirtualDisplayHdr(bool enable)
    {
        return RunOnInputDesktop([enable] { return ApplyVirtualDisplayHdr(enable); });
    }

    bool VirtualDisplayConfig::ApplyVirtualDisplayHdr(bool enable)
    {
        std::wstring dev, str;
        bool attached = false;
        DISPLAYCONFIG_PATH_TARGET_INFO target = {};
        if (!FindVddDevice(dev, str, attached) || !attached || !FindActiveTarget(dev, target))
        {
            NLog::Warning(LOG_TAG, "HDR change skipped: VDD is not an active display");
            return false;
        }

        bool supported = false, enabled = false, separateHdr = false;
        if (!ReadHdr(target, supported, enabled, separateHdr))
        {
            NLog::Warning(LOG_TAG, "Cannot read the VDD's HDR state");
            return false;
        }
        if (enabled == enable) return true;
        if (enable && !supported)
        {
            NLog::Warning(LOG_TAG, "VDD does not support HDR");
            return false;
        }

        LONG rc = ERROR_SUCCESS;
        if (separateHdr)
        {
            auto set = MakeDeviceInfo<SetHdrState>(kSetHdrState, target);
            set.value = enable ? 1u : 0u;
            rc = DisplayConfigSetDeviceInfo(&set.header);
        }
        else
        {
            auto set = MakeDeviceInfo<DISPLAYCONFIG_SET_ADVANCED_COLOR_STATE>(
                DISPLAYCONFIG_DEVICE_INFO_SET_ADVANCED_COLOR_STATE, target);
            set.enableAdvancedColor = enable ? 1u : 0u;
            rc = DisplayConfigSetDeviceInfo(&set.header);
        }

        // The switch is a modeset; confirm it (up to 2 s) before capture starts.
        for (int i = 0; rc == ERROR_SUCCESS && i < 20; ++i)
        {
            if (FindActiveTarget(dev, target) && ReadHdr(target, supported, enabled, separateHdr) &&
                enabled == enable)
            {
                NLog::Info(LOG_TAG, "VDD HDR turned %s", enable ? "on" : "off");
                return true;
            }
            Sleep(100);
        }
        NLog::Warning(LOG_TAG, "VDD HDR could not be turned %s (rc=%ld)", enable ? "on" : "off", rc);
        return false;
    }

    bool VirtualDisplayConfig::IsVirtualDisplayPresent()
    {
        std::wstring a, b; bool att = false;
        return FindVddDevice(a, b, att);
    }

    std::string VirtualDisplayConfig::GetVirtualDisplayDeviceName()
    {
        std::wstring dev, str; bool att = false;
        if (FindVddDevice(dev, str, att)) return ToUtf8(dev.c_str());
        return {};
    }

} // namespace nsdk::video

#endif // _WIN32

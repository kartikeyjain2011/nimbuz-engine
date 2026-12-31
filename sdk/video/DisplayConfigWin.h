// SPDX-License-Identifier: GPL-3.0-only
// Parts of this file come from Sunshine (https://github.com/LizardByte/Sunshine),
// Copyright (c) LizardByte and the Sunshine contributors, GPL-3.0-only.
// Changed for the Nimbuz streaming engine by NimbusPlay, 2025-2026.
// This notice goes before any other licence note in this file.

/**
 * @file sdk/video/DisplayConfigWin.h
 * @brief Windows display-configuration control (set primary display) — a 1:1
 *        port of Sunshine/libdisplaydevice's WinDisplayDevice::setAsPrimary
 *        (LizardByte/libdisplaydevice src/windows/win_display_device_primary.cpp).
 *
 * Sunshine's "ensure_primary" device-preparation option promotes a chosen
 * display to the desktop primary using the modern Windows CCD API
 * (QueryDisplayConfig / SetDisplayConfig), NOT the legacy ChangeDisplaySettingsEx.
 * The algorithm: read every active path's DISPLAYCONFIG_SOURCE_MODE, take the
 * origin of the target display, then subtract that origin from EVERY source
 * mode so the target lands at (0,0) (= primary) and all others shift to keep
 * their relative layout. SetDisplayConfig is then called with
 * SDC_SAVE_TO_DATABASE so the choice persists across reboots/sessions.
 *
 * We key the target by its GDI device name (\\.\DISPLAYn) because the capture
 * layer (NvFBCCaptureWin / DXGI) already resolves the NVIDIA VGX output's GDI
 * name from DXGI_OUTPUT_DESC.DeviceName. libdisplaydevice keys by EDID device
 * id; matching by GDI source name is equivalent for our single-NVIDIA-head VM
 * and avoids a second EDID lookup.
 *
 * Sources (verified 1:1):
 *  - LizardByte/libdisplaydevice src/windows/win_display_device_primary.cpp
 *    (setAsPrimary / isPrimary)
 *  - LizardByte/libdisplaydevice src/windows/win_api_utils.cpp
 *    (isPrimary == position (0,0), getSourceMode, getSourceIndex)
 *  - Microsoft CCD API: QueryDisplayConfig / SetDisplayConfig /
 *    DisplayConfigGetDeviceInfo — learn.microsoft.com/windows/win32/api/winuser/
 */
#ifndef NSDK_VIDEO_DISPLAYCONFIGWIN_H
#define NSDK_VIDEO_DISPLAYCONFIGWIN_H

#ifdef _WIN32

#include <string>
#include <vector>

namespace nsdk::video::win {

/**
 * @brief Check whether the display identified by its GDI device name is already
 *        the desktop primary (its CCD source-mode origin is (0,0)).
 * @param gdiDeviceName GDI device name, e.g. L"\\\\.\\DISPLAY2".
 * @return true if it is the primary display, false otherwise / on error.
 */
bool IsPrimaryDisplay(const std::wstring &gdiDeviceName);

/**
 * @brief Force the display identified by its GDI device name to become the
 *        desktop PRIMARY display, persistently (SDC_SAVE_TO_DATABASE).
 *
 * 1:1 with libdisplaydevice WinDisplayDevice::setAsPrimary: shifts every active
 * source-mode origin by the negative of the target's origin so the target moves
 * to (0,0) and the rest keep their relative positions, then applies+saves.
 *
 * @param gdiDeviceName GDI device name of the target (e.g. the NVIDIA VGX head).
 * @return true on success (or if it was already primary), false on failure.
 */
bool SetPrimaryDisplay(const std::wstring &gdiDeviceName);

/**
 * @brief Make the display identified by its GDI device name the SOLE active
 *        desktop head: deactivate every other active path so only the target
 *        remains, and place it at origin (0,0) (= primary). Persisted with
 *        SDC_SAVE_TO_DATABASE.
 *
 * WHY (verified on the NVIDIA vGPU + Virtual Display Driver VM): with BOTH the
 * VDD head (\\.\DISPLAY6) and the native NVIDIA vGPU head (\\.\DISPLAY2)
 * attached, DWM composits the live desktop lazily on the VDD — GDI BitBlt sees
 * changes but IDXGIOutputDuplication::AcquireNextFrame does not flip, so the
 * stream freezes. Sunshine/Parsec VDD setups run the VDD as the ONLY display so
 * DWM actively drives presents to it. This collapses the topology to that single
 * head, which is also exactly what the product wants (VDD primary, one clean
 * display) and what makes Desktop Duplication deliver fresh frames.
 *
 * Uses the documented CCD topology mechanism: clear DISPLAYCONFIG_PATH_ACTIVE on
 * the non-target paths + SetDisplayConfig(SDC_USE_SUPPLIED_DISPLAY_CONFIG |
 * SDC_ALLOW_CHANGES | SDC_SAVE_TO_DATABASE). Idempotent (returns true if already
 * sole). Source: learn.microsoft.com SetDisplayConfig; libdisplaydevice topology.
 *
 * @param gdiDeviceName GDI device name of the head to keep (the VDD).
 * @return true on success or if already the sole head, false on failure.
 */
bool MakeSoleDisplay(const std::wstring &gdiDeviceName);

/**
 * @brief Activate a currently-INACTIVE display (e.g. a freshly-installed Virtual
 *        Display Driver head) and make it the SOLE active desktop head, so it
 *        becomes the primary display. Persisted with SDC_SAVE_TO_DATABASE.
 *
 * This is the libdisplaydevice "EnsureOnlyDisplay" path adapted for an inactive
 * target. The legacy SDC_TOPOLOGY_EXTEND restore path returns ERROR_ACCESS_DENIED
 * (5) on this VM and a QDC_ONLY_ACTIVE_PATHS query (without QDC_VIRTUAL_MODE_AWARE)
 * returns 0 paths when a virtual display is present — so instead we:
 *   1. Query QDC_ALL_PATHS | QDC_VIRTUAL_MODE_AWARE (includes inactive paths).
 *   2. Find the target path whose DISPLAYCONFIG_TARGET_DEVICE_NAME friendly name
 *      contains one of @p targetNameSubstrings (the VDD's EDID monitor name).
 *   3. Set DISPLAYCONFIG_PATH_ACTIVE on it, clear ACTIVE on every other path, and
 *      invalidate all mode indices so the OS recomputes modes (SDC_ALLOW_CHANGES).
 *   4. Apply atomically with SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG |
 *      SDC_ALLOW_CHANGES | SDC_SAVE_TO_DATABASE | SDC_VIRTUAL_MODE_AWARE.
 *
 * Atomic: if the call fails, the current topology is unchanged (no "no display"
 * window). When the VDD is the only active head it is, by definition, primary.
 *
 * @param targetNameSubstrings Case-insensitive substrings to match the VDD's
 *        monitor friendly name (e.g. {L"Virtual Display", L"MTT", L"Idd"}).
 * @param outVddGdiName  On success, receives the VDD's GDI device name once active.
 * @return true if the VDD ends up the sole active display (or already was).
 */
bool ActivateSoleDisplayByTargetName(const std::vector<std::wstring> &targetNameSubstrings,
                                     std::wstring &outVddGdiName);

}  // namespace nsdk::video::win

#endif  // _WIN32
#endif  // NSDK_VIDEO_DISPLAYCONFIGWIN_H

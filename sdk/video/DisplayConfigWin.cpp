// SPDX-License-Identifier: GPL-3.0-only
// Parts of this file come from Sunshine (https://github.com/LizardByte/Sunshine),
// Copyright (c) LizardByte and the Sunshine contributors, GPL-3.0-only.
// Changed for the Nimbuz streaming engine by NimbusPlay, 2025-2026.
// This notice goes before any other licence note in this file.

/**
 * @file sdk/video/DisplayConfigWin.cpp
 * @brief 1:1 port of Sunshine/libdisplaydevice WinDisplayDevice::setAsPrimary
 *        using the Windows CCD API (QueryDisplayConfig / SetDisplayConfig).
 *
 * See DisplayConfigWin.h for the algorithm and source references.
 */
#ifdef _WIN32

#include "sdk/video/DisplayConfigWin.h"

#include <windows.h>
#include <iostream>
#include <optional>
#include <set>
#include <vector>
#include <cwctype>

#define NSDK_DC_TAG "DisplayConfigWin"

namespace nsdk::video::win {
namespace {

/**
 * @brief A queried active display config: paths + modes, like
 *        libdisplaydevice's queryDisplayConfig(QueryType::Active).
 */
struct DisplayConfig {
  std::vector<DISPLAYCONFIG_PATH_INFO> paths;
  std::vector<DISPLAYCONFIG_MODE_INFO> modes;
};

/**
 * @brief QueryDisplayConfig with QDC_ONLY_ACTIVE_PATHS | QDC_VIRTUAL_MODE_AWARE.
 *        Mirrors WinApiLayer::queryDisplayConfig(QueryType::Active). The size
 *        query + fetch is retried on ERROR_INSUFFICIENT_BUFFER per MS docs
 *        (the active set can change between the two calls).
 */
std::optional<DisplayConfig> QueryActiveConfig() {
  const UINT32 flags = QDC_ONLY_ACTIVE_PATHS | QDC_VIRTUAL_MODE_AWARE;
  for (int attempt = 0; attempt < 5; ++attempt) {
    UINT32 pathCount = 0, modeCount = 0;
    LONG rc = GetDisplayConfigBufferSizes(flags, &pathCount, &modeCount);
    if (rc != ERROR_SUCCESS) {
      std::cerr << "[" << NSDK_DC_TAG << "] GetDisplayConfigBufferSizes failed rc=" << rc << "\n";
      return std::nullopt;
    }

    DisplayConfig cfg;
    cfg.paths.resize(pathCount);
    cfg.modes.resize(modeCount);

    rc = QueryDisplayConfig(flags, &pathCount, cfg.paths.data(),
                            &modeCount, cfg.modes.data(), nullptr);
    if (rc == ERROR_SUCCESS) {
      cfg.paths.resize(pathCount);
      cfg.modes.resize(modeCount);
      return cfg;
    }
    if (rc != ERROR_INSUFFICIENT_BUFFER) {
      std::cerr << "[" << NSDK_DC_TAG << "] QueryDisplayConfig failed rc=" << rc << "\n";
      return std::nullopt;
    }
    // ERROR_INSUFFICIENT_BUFFER: topology changed between calls, retry.
  }
  std::cerr << "[" << NSDK_DC_TAG << "] QueryDisplayConfig kept changing, giving up\n";
  return std::nullopt;
}

/** @brief libdisplaydevice win_utils::getSourceIndex 1:1. */
std::optional<UINT32> GetSourceIndex(const DISPLAYCONFIG_PATH_INFO &path,
                                     const std::vector<DISPLAYCONFIG_MODE_INFO> &modes) {
  const UINT32 index = path.sourceInfo.sourceModeInfoIdx;
  if (index == DISPLAYCONFIG_PATH_SOURCE_MODE_IDX_INVALID) return std::nullopt;
  if (index >= modes.size()) return std::nullopt;
  return index;
}

/** @brief libdisplaydevice win_utils::getSourceMode 1:1 (mutable overload). */
DISPLAYCONFIG_SOURCE_MODE *GetSourceMode(const std::optional<UINT32> &index,
                                         std::vector<DISPLAYCONFIG_MODE_INFO> &modes) {
  if (!index.has_value() || *index >= modes.size()) return nullptr;
  auto &mode = modes[*index];
  if (mode.infoType != DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE) return nullptr;
  return &mode.sourceMode;
}

/** @brief libdisplaydevice win_utils::isPrimary 1:1: origin (0,0) == primary. */
bool IsPrimaryMode(const DISPLAYCONFIG_SOURCE_MODE &mode) {
  return mode.position.x == 0 && mode.position.y == 0;
}

/** @brief GDI device name (\\.\DISPLAYn) for a path's source, via CCD. */
std::wstring GetGdiSourceName(const DISPLAYCONFIG_PATH_INFO &path) {
  DISPLAYCONFIG_SOURCE_DEVICE_NAME name = {};
  name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
  name.header.size = sizeof(name);
  name.header.adapterId = path.sourceInfo.adapterId;
  name.header.id = path.sourceInfo.id;
  if (DisplayConfigGetDeviceInfo(&name.header) != ERROR_SUCCESS) return L"";
  return std::wstring(name.viewGdiDeviceName);
}

/** @brief Find the active path whose GDI source name matches (case-insensitive). */
const DISPLAYCONFIG_PATH_INFO *GetActivePathByGdiName(const DisplayConfig &cfg,
                                                      const std::wstring &gdiDeviceName) {
  for (const auto &path : cfg.paths) {
    if (!(path.flags & DISPLAYCONFIG_PATH_ACTIVE)) continue;
    const std::wstring name = GetGdiSourceName(path);
    if (name.empty()) continue;
    if (_wcsicmp(name.c_str(), gdiDeviceName.c_str()) == 0) return &path;
  }
  return nullptr;
}

/** @brief QueryDisplayConfig with QDC_ALL_PATHS — includes INACTIVE paths too. */
std::optional<DisplayConfig> QueryAllConfig() {
  const UINT32 flags = QDC_ALL_PATHS | QDC_VIRTUAL_MODE_AWARE;
  for (int attempt = 0; attempt < 5; ++attempt) {
    UINT32 pathCount = 0, modeCount = 0;
    LONG rc = GetDisplayConfigBufferSizes(flags, &pathCount, &modeCount);
    if (rc != ERROR_SUCCESS) {
      std::cerr << "[" << NSDK_DC_TAG << "] (all) GetDisplayConfigBufferSizes rc=" << rc << "\n";
      return std::nullopt;
    }
    DisplayConfig cfg;
    cfg.paths.resize(pathCount);
    cfg.modes.resize(modeCount);
    rc = QueryDisplayConfig(flags, &pathCount, cfg.paths.data(),
                            &modeCount, cfg.modes.data(), nullptr);
    if (rc == ERROR_SUCCESS) {
      cfg.paths.resize(pathCount);
      cfg.modes.resize(modeCount);
      return cfg;
    }
    if (rc != ERROR_INSUFFICIENT_BUFFER) {
      std::cerr << "[" << NSDK_DC_TAG << "] (all) QueryDisplayConfig rc=" << rc << "\n";
      return std::nullopt;
    }
  }
  return std::nullopt;
}

/** @brief Monitor friendly name (EDID) for a path's target, via CCD. */
std::wstring GetTargetFriendlyName(const DISPLAYCONFIG_PATH_INFO &path) {
  DISPLAYCONFIG_TARGET_DEVICE_NAME name = {};
  name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
  name.header.size = sizeof(name);
  name.header.adapterId = path.targetInfo.adapterId;
  name.header.id = path.targetInfo.id;
  if (DisplayConfigGetDeviceInfo(&name.header) != ERROR_SUCCESS) return L"";
  return std::wstring(name.monitorFriendlyDeviceName);
}

/** @brief Case-insensitive: does @p haystack contain any of @p needles? */
bool ContainsAny(const std::wstring &haystack, const std::vector<std::wstring> &needles) {
  // lowercase copy
  std::wstring lo(haystack);
  for (auto &c : lo) c = (wchar_t)towlower(c);
  for (const auto &n : needles) {
    std::wstring nlo(n);
    for (auto &c : nlo) c = (wchar_t)towlower(c);
    if (!nlo.empty() && lo.find(nlo) != std::wstring::npos) return true;
  }
  return false;
}

}  // namespace

bool IsPrimaryDisplay(const std::wstring &gdiDeviceName) {
  if (gdiDeviceName.empty()) return false;
  auto cfg = QueryActiveConfig();
  if (!cfg) return false;

  const auto *path = GetActivePathByGdiName(*cfg, gdiDeviceName);
  if (!path) return false;

  auto *src = GetSourceMode(GetSourceIndex(*path, cfg->modes), cfg->modes);
  if (!src) return false;
  return IsPrimaryMode(*src);
}

bool SetPrimaryDisplay(const std::wstring &gdiDeviceName) {
  if (gdiDeviceName.empty()) {
    std::cerr << "[" << NSDK_DC_TAG << "] GDI device name is empty!\n";
    return false;
  }

  auto cfg = QueryActiveConfig();
  if (!cfg) return false;

  // Get the current origin point of the device we want to make primary.
  POINTL origin;
  {
    const auto *path = GetActivePathByGdiName(*cfg, gdiDeviceName);
    if (!path) {
      std::cerr << "[" << NSDK_DC_TAG << "] no active path for the requested display\n";
      return false;
    }
    auto *src = GetSourceMode(GetSourceIndex(*path, cfg->modes), cfg->modes);
    if (!src) {
      std::cerr << "[" << NSDK_DC_TAG << "] target has no source mode\n";
      return false;
    }
    if (IsPrimaryMode(*src)) {
      std::wcerr << L"[" << NSDK_DC_TAG << L"] " << gdiDeviceName
                 << L" is already the primary display.\n";
      return true;
    }
    origin = src->position;
  }

  // Shift every active source-mode origin so the target moves to (0,0) and the
  // rest keep their relative layout (libdisplaydevice setAsPrimary 1:1).
  std::set<UINT32> modifiedModes;
  for (const auto &path : cfg->paths) {
    const auto sourceIndex = GetSourceIndex(path, cfg->modes);
    auto *src = GetSourceMode(sourceIndex, cfg->modes);
    if (!sourceIndex.has_value() || !src) continue;  // inactive / no source mode

    if (modifiedModes.find(*sourceIndex) != modifiedModes.end()) {
      continue;  // duplicated (cloned) source — already shifted
    }
    src->position.x -= origin.x;
    src->position.y -= origin.y;
    modifiedModes.insert(*sourceIndex);
  }

  const UINT32 flags = SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG |
                       SDC_SAVE_TO_DATABASE | SDC_VIRTUAL_MODE_AWARE;
  const LONG rc = SetDisplayConfig(static_cast<UINT32>(cfg->paths.size()), cfg->paths.data(),
                                   static_cast<UINT32>(cfg->modes.size()), cfg->modes.data(),
                                   flags);
  if (rc != ERROR_SUCCESS) {
    std::cerr << "[" << NSDK_DC_TAG << "] SetDisplayConfig failed rc=" << rc << "\n";
    return false;
  }

  std::wcerr << L"[" << NSDK_DC_TAG << L"] set PRIMARY display -> " << gdiDeviceName
             << L" (CCD SetDisplayConfig, persisted SDC_SAVE_TO_DATABASE)\n";
  return true;
}

bool MakeSoleDisplay(const std::wstring &gdiDeviceName) {
  if (gdiDeviceName.empty()) {
    std::cerr << "[" << NSDK_DC_TAG << "] MakeSoleDisplay: GDI device name is empty!\n";
    return false;
  }

  auto cfg = QueryActiveConfig();
  if (!cfg) return false;

  bool foundTarget = false;
  int activeOthers = 0;
  for (auto &path : cfg->paths) {
    if (!(path.flags & DISPLAYCONFIG_PATH_ACTIVE)) continue;
    const std::wstring name = GetGdiSourceName(path);
    if (!name.empty() && _wcsicmp(name.c_str(), gdiDeviceName.c_str()) == 0) {
      foundTarget = true;
      // Place the kept head at origin (0,0) so it is the primary.
      auto idx = GetSourceIndex(path, cfg->modes);
      auto *src = GetSourceMode(idx, cfg->modes);
      if (src) { src->position.x = 0; src->position.y = 0; }
    } else {
      // Deactivate this head. Per Microsoft SetDisplayConfig docs, clearing the
      // ACTIVE flag and invalidating its mode indices removes it from the
      // desktop topology when applied with SDC_USE_SUPPLIED_DISPLAY_CONFIG.
      path.flags &= ~DISPLAYCONFIG_PATH_ACTIVE;
      path.sourceInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
      path.targetInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
      ++activeOthers;
    }
  }

  if (!foundTarget) {
    std::wcerr << L"[" << NSDK_DC_TAG << L"] MakeSoleDisplay: no active path for "
               << gdiDeviceName << L"\n";
    return false;
  }
  if (activeOthers == 0) {
    std::wcerr << L"[" << NSDK_DC_TAG << L"] " << gdiDeviceName
               << L" is already the sole active display.\n";
    return true;
  }

  const UINT32 flags = SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG |
                       SDC_ALLOW_CHANGES | SDC_SAVE_TO_DATABASE | SDC_VIRTUAL_MODE_AWARE;
  const LONG rc = SetDisplayConfig(static_cast<UINT32>(cfg->paths.size()), cfg->paths.data(),
                                   static_cast<UINT32>(cfg->modes.size()), cfg->modes.data(),
                                   flags);
  if (rc != ERROR_SUCCESS) {
    std::cerr << "[" << NSDK_DC_TAG << "] MakeSoleDisplay SetDisplayConfig failed rc=" << rc << "\n";
    return false;
  }
  std::wcerr << L"[" << NSDK_DC_TAG << L"] made SOLE display -> " << gdiDeviceName
             << L" (deactivated " << activeOthers << L" other head(s), persisted)\n";
  return true;
}

bool ActivateSoleDisplayByTargetName(const std::vector<std::wstring> &targetNameSubstrings,
                                     std::wstring &outVddGdiName) {
  outVddGdiName.clear();
  auto cfg = QueryAllConfig();
  if (!cfg) {
    std::cerr << "[" << NSDK_DC_TAG << "] ActivateSole: QueryAllConfig failed\n";
    return false;
  }

  // Diagnostic + find the VDD target path. Prefer an inactive match; accept an
  // active match too (then we just need to isolate it).
  int vddIdx = -1;
  bool vddAlreadyActive = false;
  for (int i = 0; i < (int)cfg->paths.size(); ++i) {
    const auto &p = cfg->paths[i];
    const bool active = (p.flags & DISPLAYCONFIG_PATH_ACTIVE) != 0;
    const std::wstring tname = GetTargetFriendlyName(p);
    const std::wstring gname = active ? GetGdiSourceName(p) : L"";
    std::wcerr << L"[" << NSDK_DC_TAG << L"] path[" << i << L"] active=" << (active ? 1 : 0)
               << L" target='" << tname << L"' gdi='" << gname << L"'\n";
    if (vddIdx < 0 && ContainsAny(tname, targetNameSubstrings)) {
      vddIdx = i;
      vddAlreadyActive = active;
    }
  }

  if (vddIdx < 0) {
    // Fallback: match by adapter LUID. The VDD's IddCx adapter has a distinct
    // LUID from the NVIDIA adapter. If we know the VDD's GDI device name from
    // EnumDisplayDevices (e.g. \\.\DISPLAY6), we can find its adapter LUID from
    // an active NVIDIA path (whose LUID we know) by exclusion: pick the first
    // inactive path whose adapter LUID differs from the active NVIDIA path's LUID.
    // Per Microsoft IDD model, IddCx indirect displays have their own adapter
    // even when rendering on the NVIDIA GPU (the adapter is the IddCx UMDF host).
    LUID nvidiaLuid = {};
    bool haveNvidia = false;
    for (const auto &p : cfg->paths) {
      if (p.flags & DISPLAYCONFIG_PATH_ACTIVE) {
        nvidiaLuid = p.sourceInfo.adapterId;
        haveNvidia = true;
        break;
      }
    }
    if (haveNvidia) {
      for (int i = 0; i < (int)cfg->paths.size(); ++i) {
        const auto &p = cfg->paths[i];
        if (p.flags & DISPLAYCONFIG_PATH_ACTIVE) continue;
        // Different adapter LUID = IddCx adapter (the VDD).
        if (p.sourceInfo.adapterId.LowPart != nvidiaLuid.LowPart ||
            p.sourceInfo.adapterId.HighPart != nvidiaLuid.HighPart) {
          std::wcerr << L"[" << NSDK_DC_TAG << L"] fallback: path[" << i
                     << L"] has non-NVIDIA adapter LUID (IddCx VDD)\n";
          vddIdx = i;
          vddAlreadyActive = false;
          break;
        }
      }
    }
  }

  if (vddIdx < 0) {
    std::cerr << "[" << NSDK_DC_TAG << "] ActivateSole: no path matched VDD (by name or LUID)\n";
    return false;
  }

  // Build the supplied topology: activate ONLY the VDD path.
  int deactivated = 0;
  for (int i = 0; i < (int)cfg->paths.size(); ++i) {
    auto &p = cfg->paths[i];
    if (i == vddIdx) {
      p.flags |= DISPLAYCONFIG_PATH_ACTIVE;
      // Let the OS recompute source/target modes for the freshly activated head.
      p.sourceInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
      p.targetInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
    } else if (p.flags & DISPLAYCONFIG_PATH_ACTIVE) {
      p.flags &= ~DISPLAYCONFIG_PATH_ACTIVE;
      p.sourceInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
      p.targetInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
      ++deactivated;
    }
  }

  if (vddAlreadyActive && deactivated == 0) {
    std::wcerr << L"[" << NSDK_DC_TAG << L"] VDD is already the sole active display.\n";
    outVddGdiName = GetGdiSourceName(cfg->paths[vddIdx]);
    return true;
  }

  // Pass the full mode array; invalid indices on the touched paths make the OS
  // recompute. SDC_ALLOW_CHANGES is required because we changed the active set.
  const UINT32 flags = SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG |
                       SDC_ALLOW_CHANGES | SDC_SAVE_TO_DATABASE | SDC_VIRTUAL_MODE_AWARE;
  LONG rc = SetDisplayConfig(static_cast<UINT32>(cfg->paths.size()), cfg->paths.data(),
                             static_cast<UINT32>(cfg->modes.size()), cfg->modes.data(),
                             flags);
  if (rc != ERROR_SUCCESS) {
    // Retry letting the OS pick the entire mode table (modes=null).
    std::cerr << "[" << NSDK_DC_TAG << "] ActivateSole SetDisplayConfig rc=" << rc
              << " — retrying with OS-computed modes\n";
    rc = SetDisplayConfig(static_cast<UINT32>(cfg->paths.size()), cfg->paths.data(),
                          0, nullptr, flags);
  }
  if (rc != ERROR_SUCCESS) {
    std::cerr << "[" << NSDK_DC_TAG << "] ActivateSole SetDisplayConfig FAILED rc=" << rc << "\n";
    return false;
  }

  // Re-query active config to resolve the VDD's now-assigned GDI name.
  if (auto active = QueryActiveConfig()) {
    for (const auto &p : active->paths) {
      if (!(p.flags & DISPLAYCONFIG_PATH_ACTIVE)) continue;
      if (ContainsAny(GetTargetFriendlyName(p), targetNameSubstrings)) {
        outVddGdiName = GetGdiSourceName(p);
        break;
      }
    }
  }
  std::wcerr << L"[" << NSDK_DC_TAG << L"] activated VDD as SOLE display (deactivated "
             << deactivated << L" head(s)); gdi='" << outVddGdiName
             << L"' (persisted SDC_SAVE_TO_DATABASE)\n";
  return true;
}

}  // namespace nsdk::video::win

#endif  // _WIN32

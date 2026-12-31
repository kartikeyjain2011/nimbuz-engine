/*
 * nv_display_ctl - Dynamic display mode control for the NimbusPlay VGX virtual
 * display, built against the OFFICIAL NVIDIA NvAPI SDK (third_party/nvapi).
 *
 * Enterprise mechanism for applying ANY resolution + refresh on demand:
 *   1. NvAPI_DISP_GetTiming(displayId, {W,H,Hz, CVT-RB}, &NV_TIMING)
 *        -> NVIDIA's own driver computes the exact VESA timing. No hand math.
 *   2. NvAPI_DISP_TryCustomDisplay(displayIds, 1, &NV_CUSTOM_DISPLAY{timing})
 *        -> applies the arbitrary mode on the VGX head (transient).
 *   3. (optional) NvAPI_DISP_SaveCustomDisplay(...) -> persist so it enumerates.
 *   4. ChangeDisplaySettingsEx(dev, &DEVMODE{w,h,freq}, CDS_UPDATEREGISTRY)
 *        -> Win32 applies it to the desktop (Microsoft documented path).
 *
 * Structs / prototypes (NV_TIMING, NV_TIMING_INPUT, NV_CUSTOM_DISPLAY,
 * NvAPI_DISP_GetTiming/TryCustomDisplay/SaveCustomDisplay, NV_TIMING_OVERRIDE_CVT_RB)
 * come 1:1 from <nvapi.h> — NOT hand-typed.
 *
 * Refs (verified): NVAPI Display Control group
 *   https://archive.docs.nvidia.com/gameworks/content/gameworkslibrary/coresdk/nvapi/index.html
 *   Microsoft ChangeDisplaySettingsEx (winuser.h).
 *
 * Usage:
 *   nv_display_ctl.exe --list
 *   nv_display_ctl.exe --set 1920x1080@240         (apply, no persist)
 *   nv_display_ctl.exe --set 3840x2160@120 --save  (apply + persist)
 *   nv_display_ctl.exe --set 1920x1080@60 --no-os   (NvAPI only, skip ChangeDisplaySettings)
 *
 * Exit 0 = success. MIT License - Copyright (c) 2025 NimbusPlay.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "nvapi.h"

static const char* StatusStr(NvAPI_Status s)
{
    static char buf[64];
    NvAPI_ShortString sz = {0};
    if (NvAPI_GetErrorMessage(s, sz) == NVAPI_OK) {
        std::snprintf(buf, sizeof(buf), "%s", sz);
    } else {
        std::snprintf(buf, sizeof(buf), "status=%d", (int)s);
    }
    return buf;
}

// Resolve the NVIDIA display we drive. We force the NVIDIA VGX head to be the
// GDI primary (see _set_nvidia_primary.ps1). NvAPI_DISP_GetDisplayIdByDisplayName
// maps a Win32 device name ("\\.\DISPLAYn") to an NvAPI displayId.
static bool GetVgxDisplayId(NvU32& outId)
{
    // 1) Win32 GDI primary device name -> NvAPI displayId.
    DISPLAY_DEVICEW dd = {0}; dd.cb = sizeof(dd);
    for (DWORD i = 0; EnumDisplayDevicesW(NULL, i, &dd, 0); ++i, dd.cb = sizeof(dd)) {
        if (!(dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE)) continue;
        char name[64] = {0};
        WideCharToMultiByte(CP_ACP, 0, dd.DeviceName, -1, name, sizeof(name), NULL, NULL);
        NvU32 id = 0;
        if (NvAPI_DISP_GetDisplayIdByDisplayName(name, &id) == NVAPI_OK && id != 0) {
            outId = id; return true;
        }
        break;
    }
    // 2) Fallback: first NVIDIA display handle -> name -> displayId.
    NvDisplayHandle h = 0;
    for (NvU32 i = 0; NvAPI_EnumNvidiaDisplayHandle(i, &h) == NVAPI_OK; ++i) {
        NvAPI_ShortString name = {0};
        if (NvAPI_GetAssociatedNvidiaDisplayName(h, name) != NVAPI_OK) continue;
        NvU32 id = 0;
        if (NvAPI_DISP_GetDisplayIdByDisplayName(name, &id) == NVAPI_OK && id != 0) {
            outId = id; return true;
        }
    }
    return false;
}

static bool ParseMode(const char* arg, NvU32& w, NvU32& h, float& rr)
{
    // "WxH@R"  e.g. 1920x1080@240
    int W=0, H=0; float R=0.0f;
    if (std::sscanf(arg, "%dx%d@%f", &W, &H, &R) == 3 && W>0 && H>0 && R>0) {
        w=(NvU32)W; h=(NvU32)H; rr=R; return true;
    }
    return false;
}

static bool ApplyToOS(NvU32 w, NvU32 h, NvU32 freqHz)
{
    // Microsoft ChangeDisplaySettingsEx on the GDI primary (NULL device).
    DEVMODEW dm = {0};
    dm.dmSize = sizeof(dm);
    dm.dmPelsWidth  = w;
    dm.dmPelsHeight = h;
    dm.dmBitsPerPel = 32;
    dm.dmDisplayFrequency = freqHz;
    dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY;
    LONG rc = ChangeDisplaySettingsExW(NULL, &dm, NULL, CDS_UPDATEREGISTRY, NULL);
    fprintf(stderr, "[nv-dispctl] ChangeDisplaySettingsEx(%ux%u@%u) -> %ld %s\n",
            w, h, freqHz, rc, rc == DISP_CHANGE_SUCCESSFUL ? "OK" : "FAIL");
    return rc == DISP_CHANGE_SUCCESSFUL;
}

int main(int argc, char** argv)
{
    const char* setArg = nullptr;
    bool doList = false, doSave = false, skipOs = false;
    for (int i = 1; i < argc; ++i) {
        if (!_stricmp(argv[i], "--set") && i+1 < argc) setArg = argv[++i];
        else if (!_stricmp(argv[i], "--list"))   doList = true;
        else if (!_stricmp(argv[i], "--save"))   doSave = true;
        else if (!_stricmp(argv[i], "--no-os"))  skipOs = true;
    }
    if (!setArg && !doList) {
        fprintf(stderr, "usage: nv_display_ctl --set WxH@R [--save] [--no-os] | --list\n");
        return 2;
    }

    NvAPI_Status s = NvAPI_Initialize();
    if (s != NVAPI_OK) { fprintf(stderr, "[nv-dispctl] NvAPI_Initialize failed (%s)\n", StatusStr(s)); return 3; }

    NvU32 displayId = 0;
    if (!GetVgxDisplayId(displayId)) {
        fprintf(stderr, "[nv-dispctl] could not resolve NVIDIA displayId\n");
        NvAPI_Unload(); return 4;
    }
    fprintf(stderr, "[nv-dispctl] NVIDIA displayId = 0x%08X\n", displayId);

    if (doList) {
        // Report current OS modes via Win32 (driver-enumerated list).
        DEVMODEW dm = {0}; dm.dmSize = sizeof(dm);
        fprintf(stderr, "[nv-dispctl] enumerating current OS display modes:\n");
        for (int i = 0; EnumDisplaySettingsW(NULL, i, &dm); ++i) {
            if (dm.dmBitsPerPel >= 32)
                printf("  %lux%lu@%lu\n", dm.dmPelsWidth, dm.dmPelsHeight, dm.dmDisplayFrequency);
        }
        if (!setArg) { NvAPI_Unload(); return 0; }
    }

    NvU32 w=0, h=0; float rr=0.0f;
    if (!ParseMode(setArg, w, h, rr)) {
        fprintf(stderr, "[nv-dispctl] bad --set '%s' (want WxH@R)\n", setArg);
        NvAPI_Unload(); return 2;
    }

    // 1) Ask the NVIDIA driver to compute exact CVT-RB timing for this mode.
    NV_TIMING_INPUT ti = {0};
    ti.version = NV_TIMING_INPUT_VER;
    ti.width   = w;
    ti.height  = h;
    ti.rr      = rr;
    ti.type    = NV_TIMING_OVERRIDE_CVT_RB;   // VESA CVT reduced blanking
    NV_TIMING timing = {0};
    s = NvAPI_DISP_GetTiming(displayId, &ti, &timing);
    if (s != NVAPI_OK) {
        fprintf(stderr, "[nv-dispctl] NvAPI_DISP_GetTiming(%ux%u@%.3f) failed (%s)\n", w, h, rr, StatusStr(s));
        NvAPI_Unload(); return 5;
    }
    fprintf(stderr, "[nv-dispctl] timing: %ux%u pclk=%u(10kHz) HTotal=%u VTotal=%u rrx1k=%u\n",
            timing.HVisible, timing.VVisible, timing.pclk, timing.HTotal, timing.VTotal, timing.etc.rrx1k);

    // 2) Try the custom display on the VGX head.
    NV_CUSTOM_DISPLAY cd = {0};
    cd.version       = NV_CUSTOM_DISPLAY_VER;
    cd.width         = w;
    cd.height        = h;
    cd.depth         = 32;
    cd.colorFormat   = NV_FORMAT_A8R8G8B8;
    cd.srcPartition.x = 0.0f; cd.srcPartition.y = 0.0f;
    cd.srcPartition.w = 1.0f; cd.srcPartition.h = 1.0f;
    cd.xRatio        = 1.0f;
    cd.yRatio        = 1.0f;
    cd.timing        = timing;
    cd.hwModeSetOnly = 0;

    NvU32 ids[1] = { displayId };
    s = NvAPI_DISP_TryCustomDisplay(ids, 1, &cd);
    if (s != NVAPI_OK) {
        fprintf(stderr, "[nv-dispctl] NvAPI_DISP_TryCustomDisplay failed (%s)\n", StatusStr(s));
        NvAPI_Unload(); return 6;
    }
    fprintf(stderr, "[nv-dispctl] TryCustomDisplay OK for %ux%u@%.3f\n", w, h, rr);

    // 3) Persist if requested (so Windows enumerates it across sessions).
    bool saved = true;
    if (doSave) {
        s = NvAPI_DISP_SaveCustomDisplay(ids, 1, TRUE, TRUE);
        saved = (s == NVAPI_OK);
        fprintf(stderr, "[nv-dispctl] SaveCustomDisplay -> %s\n", StatusStr(s));
    }

    // 4) Apply to the desktop via Win32 (unless NvAPI-only requested).
    bool ok = true;
    if (!skipOs) ok = ApplyToOS(w, h, (NvU32)(rr + 0.5f));

    NvAPI_Unload();
    if (ok && !saved) { fprintf(stderr, "[nv-dispctl] mode applied but not saved\n"); return 8; }
    if (ok) { printf("OK %ux%u@%.0f\n", w, h, rr); return 0; }
    return 7;
}

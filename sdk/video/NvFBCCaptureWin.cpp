// SPDX-License-Identifier: GPL-3.0-only
// Parts of this file come from Sunshine (https://github.com/LizardByte/Sunshine),
// Copyright (c) LizardByte and the Sunshine contributors, GPL-3.0-only.
// Changed for the Nimbuz streaming engine by NimbusPlay, 2025-2026.
// This notice goes before any other licence note in this file.

/*
 * NimbusStream SDK — Windows Desktop Capture via DXGI Desktop Duplication
 *
 * This is a 1:1 port of Sunshine's Windows capture path
 * (.sunshine-ref/src/platform/windows/display_base.cpp :: duplication_t and
 *  display_vram.cpp). Sunshine is the proven, production reference for
 *  low-latency Windows desktop streaming, and it uses the DirectX Desktop
 *  Duplication API (IDXGIOutputDuplication), NOT Windows.Graphics.Capture.
 *
 * WHY DXGI DESKTOP DUPLICATION (replacing the prior WGC backend):
 *   WGC (Windows.Graphics.Capture) raises FrameArrived ONLY when the DWM
 *   compositor presents a NEW frame. On a static desktop (no game running) the
 *   compositor stops presenting after the initial few frames, FrameArrived
 *   stops firing, and the capture loop stalls (verified on the live server:
 *   ~12-20 frames then fps=0 / permanent black screen).
 *
 *   DXGI Desktop Duplication's IDXGIOutputDuplication::AcquireNextFrame(timeout)
 *   instead returns DXGI_ERROR_WAIT_TIMEOUT when no new frame is available
 *   within the timeout, so the loop NEVER blocks indefinitely. On timeout we
 *   re-emit the last captured surface, giving a steady target-FPS stream even
 *   on a completely static desktop. This is exactly Sunshine's behaviour
 *   (capture_e::timeout -> re-snapshot the previous image).
 *
 * Sunshine duplication_t mapping (verified, no guessing):
 *   - init():        IDXGIOutput5::DuplicateOutput1 (FP16 + BGRA8 supported formats)
 *                    with IDXGIOutput1::DuplicateOutput fallback; retry 2x/200ms.
 *   - next_frame():  release_frame() then AcquireNextFrame(timeout, &info, &res):
 *                      S_OK                 -> ok    (new desktop image)
 *                      DXGI_ERROR_WAIT_TIMEOUT -> timeout (re-emit last frame)
 *                      WAIT_ABANDONED /
 *                      DXGI_ERROR_ACCESS_LOST /
 *                      DXGI_ERROR_ACCESS_DENIED -> reinit (recreate duplication)
 *   - release_frame(): ReleaseFrame() before each subsequent AcquireNextFrame.
 *
 * Zero-copy-to-NVENC data flow (identical tail to the Linux NvFBC path — the
 * encoder side is unchanged and already proven: real 54544-byte IDR + P-frames):
 *   IDXGIOutput (NVIDIA VGX head) -> DuplicateOutput1
 *     -> AcquireNextFrame() -> IDXGIResource -> ID3D11Texture2D
 *     -> BGRA8: CopySubresourceRegion into desktopTex (TexturePS scales other sizes)
 *        scRGB FP16 (HDR desktop): ScRgbToSrgbPS shader pass into desktopTex
 *     -> CopyResource into our registered sharedTex, pointer drawn by shader
 *        from GetFramePointerShape (no GDI, no CPU readback)
 *     -> ReleaseFrame()
 *     -> cuGraphicsMapResources / cuGraphicsSubResourceGetMappedArray
 *     -> cuMemcpy2D (CUarray -> linear CUdeviceptr, on-GPU)
 *     -> NVENC input as NV_ENC_BUFFER_FORMAT_ARGB (NVENC does ARGB->NV12 CSC)
 *
 * Verified sources (no guessing):
 *   - Sunshine: .sunshine-ref/src/platform/windows/display_base.cpp (duplication_t)
 *   - Microsoft: IDXGIOutputDuplication::AcquireNextFrame / ReleaseFrame
 *     learn.microsoft.com/windows/win32/api/dxgi1_2/
 *   - Microsoft: IDXGIOutput5::DuplicateOutput1 / IDXGIOutput1::DuplicateOutput
 *     learn.microsoft.com/windows/win32/api/dxgi1_5/ , dxgi1_2/
 *   - CUDA Driver API D3D11 interop (cuGraphicsD3D11RegisterResource / Map /
 *     cuGraphicsSubResourceGetMappedArray) — docs.nvidia.com cuda-driver-api
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef _WIN32

#include "NvFBCCapture.h"
#include "sdk/video/DisplayConfigWin.h"  // CCD-API set-primary (Sunshine 1:1)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <cmath>
#include <windows.h>
#include <processthreadsapi.h>      // ProcessIdToSessionId
#include <d3d11.h>
#include <dxgi1_2.h>                // IDXGIOutput1, IDXGIOutputDuplication
#include <dxgi1_5.h>               // IDXGIOutput5, DuplicateOutput1
#include <cudaD3D11.h>              // CUDA Driver API D3D11 interop

#include <atomic>
#include <mutex>
#include <string>
#include <iostream>
#include <chrono>
#include <thread>
#include <algorithm>
#include <vector>
#include <climits>
#include <cstdlib>                  // std::getenv
#include <cstring>                  // std::memcpy, std::strlen
#include <cwchar>                   // _wcsicmp, wcsncpy_s (desktop-name compare)

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

// Win10 1809+ high-resolution waitable timer flag (Sunshine 1:1). Define
// defensively in case the toolchain's headers predate it.
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

namespace
{
    static const char* LOG_TAG = "NvFBCCaptureWin(DXGI-DD)";

    template <typename T>
    inline void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

    static const char* CuErr(CUresult r)
    {
        const char* s = nullptr;
        cuGetErrorString(r, &s);
        return s ? s : "?";
    }

    // High-precision frame-pacing timer — 1:1 with Sunshine's
    // win32_high_precision_timer (.sunshine-ref/src/platform/windows/misc.cpp).
    // std::this_thread::sleep_* on Windows honours the system timer resolution
    // (~15.6ms by default), which overshoots a 16.67ms (60fps) target wildly and
    // causes unstable FPS. A CREATE_WAITABLE_TIMER_HIGH_RESOLUTION waitable timer
    // gives sub-millisecond precision (Win10 1809+), with a plain waitable-timer
    // fallback on older builds.
    static HANDLE CreatePaceTimer()
    {
        HANDLE t = CreateWaitableTimerExW(nullptr, nullptr,
                                          CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (!t)
            t = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
        return t;
    }

    // Sleep precisely for 'duration' using the waitable timer (Sunshine sleep_for
    // 1:1: due_time = duration_ns / -100 → negative = relative, 100ns units).
    static void PreciseSleepFor(HANDLE timer, std::chrono::nanoseconds duration)
    {
        if (duration <= std::chrono::nanoseconds(0)) return;
        if (timer)
        {
            LARGE_INTEGER due;
            due.QuadPart = duration.count() / -100;
            if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
            {
                WaitForSingleObject(timer, INFINITE);
                return;
            }
        }
        std::this_thread::sleep_for(duration); // fallback
    }

    // DXGI Desktop Duplication requires an interactive session (it cannot run in
    // Session 0 — there is no desktop/compositor there). Same guard as Sunshine,
    // which is only ever launched in an interactive session.
    static bool IsRunningInSession0(DWORD& outSession)
    {
        outSession = 0;
        if (!ProcessIdToSessionId(GetCurrentProcessId(), &outSession))
            return false;
        return outSession == 0;
    }

    static std::string AdapterName(IDXGIAdapter1* a)
    {
        DXGI_ADAPTER_DESC1 d = {};
        a->GetDesc1(&d);
        char name[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, d.Description, -1, name, sizeof(name), nullptr, nullptr);
        return std::string(name);
    }

    // DXGI Desktop Duplication returns the desktop WITHOUT a hardware-overlaid
    // pointer. GpuPostProcess (below) blends DDA's own pointer shape/position on
    // the GPU, as the Microsoft Desktop Duplication sample and Sunshine do.
    //
    // CRITICAL (Sunshine syncThreadDesktop 1:1): The capture thread is spawned by
    // NimbusSvc (Session 0 SYSTEM) via CreateProcessAsUser into Session 1. Even
    // though the PROCESS is in Session 1, the capture THREAD's desktop binding
    // starts as the process default (which may not be the interactive input desktop).
    // GetCursorInfo REQUIRES the calling thread to be on the input desktop — it
    // returns FALSE otherwise (verified on live VM: ok=False flags=0 hCursor=0x0).
    // Sunshine calls syncThreadDesktop() before every capture/cursor operation for
    // this exact reason (src/platform/windows/display_base.cpp line 74, 102, 402).
    // Per Microsoft docs (learn.microsoft.com/windows/win32/api/winuser/nf-winuser-
    // setthreaddesktop): "The SetThreadDesktop function will fail if the calling
    // thread has any windows or hooks on its current desktop."
    // Our capture thread has no windows/hooks, so this is safe.

    // ========================================================================
    // BindThreadToInputDesktop
    //
    // Binds the CALLING thread to the current input desktop, at most one live
    // HDESK per thread, refreshed only when the input desktop actually changes
    // (console <-> Winlogon/secure desktop, fast user switch, UAC prompt).
    //
    // The previous code did OpenInputDesktop -> SetThreadDesktop -> CloseDesktop
    // inline on every captured frame. Per the Microsoft CloseDesktop reference:
    //   "The CloseDesktop function will fail if any thread in the calling
    //    process is using the specified desktop handle."
    // SetThreadDesktop is precisely what makes the thread use it, so that
    // CloseDesktop always failed and the handle leaked once per frame. Measured
    // on golden-windows-build: 60.08 handles/second against a capture loop
    // running at exactly 60.0 fps -- 1.001 handles per captured frame --
    // climbing from 4,350 to 34,388 handles over 500 seconds. Left alone this
    // exhausts USERProcessHandleQuota (default 10,000 USER objects), after
    // which OpenInputDesktop returns NULL and GetCursorInfo / GetDC / BitBlt
    // begin to fail with no recovery path.
    //
    // Correct ordering: only close the PREVIOUS handle once SetThreadDesktop
    // has already moved this thread onto the new one.
    // Sources: Microsoft Learn OpenInputDesktop, SetThreadDesktop,
    //          CloseDesktop, GetUserObjectInformationW (UOI_NAME).
    // ========================================================================
    static void BindThreadToInputDesktop()
    {
        // One binding per thread. The capture thread is long-lived, so in
        // steady state this performs a name comparison and nothing else.
        static thread_local HDESK  s_boundDesk = nullptr;
        static thread_local WCHAR  s_boundName[256] = {};

        HDESK candidate = OpenInputDesktop(DF_ALLOWOTHERACCOUNTHOOK, FALSE, GENERIC_ALL);
        if (!candidate)
            return;

        // OpenInputDesktop returns a fresh handle every call even for the same
        // desktop, so identity has to be established by name rather than by
        // comparing handle values.
        WCHAR name[256] = {};
        DWORD needed = 0;
        if (!GetUserObjectInformationW(candidate, UOI_NAME, name, sizeof(name), &needed))
            name[0] = L'\0';

        if (s_boundDesk != nullptr && name[0] != L'\0' && _wcsicmp(name, s_boundName) == 0)
        {
            // Already bound to this desktop. The thread is using s_boundDesk,
            // not this extra handle, so closing the extra one is safe and is
            // what stops the per-frame leak.
            CloseDesktop(candidate);
            return;
        }

        if (!SetThreadDesktop(candidate))
        {
            // Keep the existing binding; a failed switch must not drop it.
            CloseDesktop(candidate);
            return;
        }

        // The thread has moved off the old desktop, so it can now be released.
        if (s_boundDesk != nullptr)
            CloseDesktop(s_boundDesk);

        s_boundDesk = candidate;
        wcsncpy_s(s_boundName, name, _TRUNCATE);
    }

    // ── GDI desktop capture (opt-in only: NIMBUS_ALLOW_GDI_CAPTURE=1) ───────────
    // Reads every frame back through the CPU, so it is reserved for a display
    // the NVIDIA adapter cannot duplicate. (The frozen-frame VDD symptom that
    // once motivated it was LastPresentTime gating, fixed in GrabFrame.) Fills
    // the CUDA-registered sharedTex from the live screen via IDXGISurface1::GetDC
    // and draws the cursor on top: Sunshine's display_gdi.cpp backend.
    //
    // Source refs (verified): Sunshine .sunshine-ref/src/platform/windows/
    //   display_gdi.cpp (BitBlt(CAPTUREBLT) of the screen DC into a GDI surface);
    //   Microsoft BitBlt / GetDC(NULL) (whole-desktop DC); IDXGISurface1::GetDC.
    static bool CompositeDesktopGDI(ID3D11Texture2D* tex, int originX, int originY,
                                    uint32_t w, uint32_t h)
    {
        if (!tex) return false;

        // Bind this thread to the live input desktop so the screen DC reads the
        // real composited pixels (service-launched threads start off the input
        // desktop -> GetDC(NULL) would read black). Sunshine syncThreadDesktop 1:1.
        BindThreadToInputDesktop();

        IDXGISurface1* surf = nullptr;
        if (FAILED(tex->QueryInterface(__uuidof(IDXGISurface1), reinterpret_cast<void**>(&surf))) || !surf)
            return false;

        bool ok = false;
        HDC dstDC = nullptr;
        if (SUCCEEDED(surf->GetDC(FALSE, &dstDC)) && dstDC)
        {
            HDC screenDC = GetDC(nullptr);   // whole virtual desktop DC
            if (screenDC)
            {
                // CAPTUREBLT includes layered/transparent windows (Sunshine 1:1).
                ok = BitBlt(dstDC, 0, 0, static_cast<int>(w), static_cast<int>(h),
                            screenDC, originX, originY, SRCCOPY | CAPTUREBLT) != FALSE;
                ReleaseDC(nullptr, screenDC);
            }
            // Draw the OS hardware cursor on top (DDA/BitBlt do not include it).
            CURSORINFO ci = {}; ci.cbSize = sizeof(ci);
            if (GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING) && ci.hCursor)
            {
                int hotx = 0, hoty = 0; ICONINFO ii = {};
                if (GetIconInfo(ci.hCursor, &ii))
                {
                    hotx = static_cast<int>(ii.xHotspot);
                    hoty = static_cast<int>(ii.yHotspot);
                    if (ii.hbmColor) DeleteObject(ii.hbmColor);
                    if (ii.hbmMask)  DeleteObject(ii.hbmMask);
                }
                DrawIconEx(dstDC, ci.ptScreenPos.x - originX - hotx,
                           ci.ptScreenPos.y - originY - hoty, ci.hCursor, 0, 0, 0, nullptr, DI_NORMAL);
            }
            surf->ReleaseDC(nullptr);
        }
        surf->Release();
        return ok;
    }

    // NVENC receives the CUDA copy as four bytes per pixel in ARGB/BGRA8 form.
    // CopySubresourceRegion is a bitwise copy; it cannot convert an HDR/scRGB
    // R16G16B16A16_FLOAT desktop surface into that 8-bit texture. Keep DDA
    // only when it has provided a copy-compatible BGRA surface.
    static bool IsBgra8CaptureFormat(DXGI_FORMAT format) noexcept
    {
        return format == DXGI_FORMAT_B8G8R8A8_UNORM ||
               format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    }

    // GDI capture reads every frame back through the CPU (~35 ms per 1080p
    // frame on the vGPU). It is never chosen automatically; an operator can
    // still opt in for a display the NVIDIA adapter cannot duplicate.
    static bool GdiCaptureAllowed()
    {
        const char* e = std::getenv("NIMBUS_ALLOW_GDI_CAPTURE");
        return e && e[0] == '1';
    }

    // ── GPU frame post-processing (DDA path) ─────────────────────────────────
    // One fullscreen-triangle vertex shader drives two pixel shaders:
    //   ScRgbToSrgbPS  HDR desktop (scRGB FP16, 1.0 = 80 nits) -> SDR sRGB BGRA8
    //   TexturePS      pointer image drawn into a viewport at the pointer rect,
    //                  and an SDR desktop whose size differs from the stream
    // Positioning the pointer with the viewport needs no vertex or constant
    // buffer: the triangle is clipped to the viewport, so uv 0..1 spans it.
    constexpr const char* kCaptureShaders = R"HLSL(
struct VsOut
{
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

VsOut FullscreenVS(uint id : SV_VertexID)
{
    VsOut o;
    o.uv  = float2((id << 1) & 2, id & 2);
    o.pos = float4(o.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

Texture2D<float4> source       : register(t0);
SamplerState      imageSampler : register(s0);

cbuffer ScRgbParams : register(b0)
{
    float4 sdrScale;   // x: 80 nits / SDR white level, y: SDR white level in nits
};

// HDR10 output: linear BT.709 -> BT.2020 (ITU-R BT.2087), then SMPTE ST 2084.
static const float3x3 k709To2020 = {
    0.627404, 0.329283, 0.043313,
    0.069097, 0.919540, 0.011362,
    0.016391, 0.088013, 0.895595
};

float3 EncodePq(float3 linear709, float nitsPerUnit)
{
    // scRGB reaches colours outside BT.709 with negative values, so clamp only
    // after the matrix.
    float3 y = saturate(max(mul(k709To2020, linear709), 0.0) * nitsPerUnit / 10000.0);
    float3 p = pow(y, 0.1593017578125);
    return pow((0.8359375 + 18.8515625 * p) / (1.0 + 18.6875 * p), 78.84375);
}

float3 DecodeSrgb(float3 c)
{
    return lerp(pow((c + 0.055) / 1.055, 2.4), c / 12.92, step(c, 0.04045));
}

float3 EncodeSrgb(float3 c)
{
    float3 lo = c * 12.92;
    float3 hi = 1.055 * pow(c, 1.0 / 2.4) - 0.055;
    return lerp(hi, lo, step(c, 0.0031308));
}

float4 ScRgbToSrgbPS(VsOut i) : SV_Target
{
    float3 linearColor = saturate(source.Sample(imageSampler, i.uv).rgb * sdrScale.x);
    return float4(EncodeSrgb(linearColor), 1.0);
}

float4 TexturePS(VsOut i) : SV_Target
{
    return source.Sample(imageSampler, i.uv);
}

float4 ScRgbToPqPS(VsOut i) : SV_Target
{
    return float4(EncodePq(source.Sample(imageSampler, i.uv).rgb, 80.0), 1.0);
}

// SDR pixels (the pointer, or an SDR frame) shown at the SDR white level.
float4 SrgbToPqPS(VsOut i) : SV_Target
{
    float4 c = source.Sample(imageSampler, i.uv);
    return float4(EncodePq(DecodeSrgb(c.rgb), sdrScale.y), c.a);
}

// Inverting pointer pixels; blended as source - destination.
float4 InvertPqPS(VsOut i) : SV_Target
{
    float4 c = source.Sample(imageSampler, i.uv);
    if (c.a == 0.0) discard;
    return float4(EncodePq(DecodeSrgb(c.rgb), sdrScale.y), 1.0);
}

// CUDA cannot register R10G10B10A2, so the same 32 bits go into an R32_UINT.
uint PackRgb10PS(VsOut i) : SV_Target
{
    uint3 c = (uint3)round(saturate(source.Load(int3(i.pos.xy, 0)).rgb) * 1023.0);
    return c.r | (c.g << 10) | (c.b << 20) | (3u << 30);
}
)HLSL";

    using D3DCompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*,
                                          LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);

    // d3dcompiler_47.dll ships with Windows 10+, so loading it at runtime keeps
    // the build free of an extra import library.
    static ID3DBlob* CompileCaptureShader(const char* entry, const char* target)
    {
        static const D3DCompileFn compile = []() -> D3DCompileFn {
            HMODULE module = LoadLibraryW(L"d3dcompiler_47.dll");
            return module ? reinterpret_cast<D3DCompileFn>(GetProcAddress(module, "D3DCompile")) : nullptr;
        }();
        if (!compile)
        {
            std::cerr << "[" << LOG_TAG << "] d3dcompiler_47.dll unavailable; GPU post-processing disabled\n";
            return nullptr;
        }

        constexpr UINT kOptimizationLevel3 = 1u << 15;  // D3DCOMPILE_OPTIMIZATION_LEVEL3
        ID3DBlob* code = nullptr;
        ID3DBlob* errors = nullptr;
        const HRESULT hr = compile(kCaptureShaders, std::strlen(kCaptureShaders), "nimbus_capture.hlsl",
                                   nullptr, nullptr, entry, target, kOptimizationLevel3, 0, &code, &errors);
        if (FAILED(hr))
        {
            std::cerr << "[" << LOG_TAG << "] shader " << entry << " failed to compile: 0x" << std::hex << hr
                      << std::dec << " "
                      << (errors ? static_cast<const char*>(errors->GetBufferPointer()) : "") << "\n";
            SafeRelease(errors);
            SafeRelease(code);
            return nullptr;
        }
        SafeRelease(errors);
        return code;
    }

    // DISPLAYCONFIG_SDR_WHITE_LEVEL, declared locally because wingdi.h only
    // exposes it for newer NTDDI targets than this project's _WIN32_WINNT.
    struct SdrWhiteLevelInfo
    {
        DISPLAYCONFIG_DEVICE_INFO_HEADER header;
        ULONG                            SDRWhiteLevel;  // 1000 == 80 nits
    };
    constexpr auto kGetSdrWhiteLevel = static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(11);

    // Nits at which Windows composes SDR content while this output is in HDR
    // mode (Settings > Display > HDR > SDR content brightness); 0 if unknown.
    static float QuerySdrWhiteNits(const wchar_t* gdiDeviceName)
    {
        UINT32 pathCount = 0, modeCount = 0;
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS)
            return 0.0f;
        std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
        if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(),
                               nullptr) != ERROR_SUCCESS)
            return 0.0f;

        for (UINT32 i = 0; i < pathCount; ++i)
        {
            DISPLAYCONFIG_SOURCE_DEVICE_NAME source = {};
            source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
            source.header.size = sizeof(source);
            source.header.adapterId = paths[i].sourceInfo.adapterId;
            source.header.id = paths[i].sourceInfo.id;
            if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS ||
                _wcsicmp(source.viewGdiDeviceName, gdiDeviceName) != 0)
                continue;

            SdrWhiteLevelInfo white = {};
            white.header.type = kGetSdrWhiteLevel;
            white.header.size = sizeof(white);
            white.header.adapterId = paths[i].targetInfo.adapterId;
            white.header.id = paths[i].targetInfo.id;
            if (DisplayConfigGetDeviceInfo(&white.header) != ERROR_SUCCESS)
                return 0.0f;
            return static_cast<float>(white.SDRWhiteLevel) * 80.0f / 1000.0f;
        }
        return 0.0f;
    }

    // Converts a DXGI pointer shape into two BGRA images: `color` is drawn with
    // alpha blending, `invert` (white where the pointer inverts the screen) with
    // an inverting blend. Monochrome and masked-color pointers need both.
    static bool BuildPointerImages(const DXGI_OUTDUPL_POINTER_SHAPE_INFO& info, const uint8_t* shape,
                                   std::vector<uint32_t>& color, std::vector<uint32_t>& invert,
                                   UINT& width, UINT& height, bool& anyInvert)
    {
        const bool monochrome = (info.Type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MONOCHROME);
        width = info.Width;
        height = monochrome ? info.Height / 2 : info.Height;
        if (width == 0 || height == 0 || width > 512 || height > 512) return false;

        color.assign(static_cast<size_t>(width) * height, 0u);
        invert.assign(static_cast<size_t>(width) * height, 0u);
        anyInvert = false;
        for (UINT y = 0; y < height; ++y)
        {
            for (UINT x = 0; x < width; ++x)
            {
                const size_t at = static_cast<size_t>(y) * width + x;
                if (monochrome)
                {
                    const uint8_t bit = static_cast<uint8_t>(0x80u >> (x % 8));
                    const bool andBit = (shape[y * info.Pitch + x / 8] & bit) != 0;
                    const bool xorBit = (shape[(y + height) * info.Pitch + x / 8] & bit) != 0;
                    if (!andBit)
                        color[at] = xorBit ? 0xFFFFFFFFu : 0xFF000000u;
                    else if (xorBit)
                    {
                        invert[at] = 0xFFFFFFFFu;
                        anyInvert = true;
                    }
                    continue;
                }

                uint32_t pixel = 0;
                std::memcpy(&pixel, shape + y * info.Pitch + x * 4, sizeof(pixel));
                if (info.Type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_COLOR)
                    color[at] = pixel;
                else if (info.Type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MASKED_COLOR)
                {
                    // Alpha is a mask here: 0 replaces the screen pixel, 0xFF XORs it.
                    if ((pixel >> 24) == 0)
                        color[at] = pixel | 0xFF000000u;
                    else if ((pixel & 0x00FFFFFFu) != 0)
                    {
                        invert[at] = pixel | 0xFF000000u;
                        anyInvert = true;
                    }
                }
                else
                    return false;
            }
        }
        return true;
    }

    struct GpuPostProcess
    {
        ID3D11VertexShader*       vs           = nullptr;
        ID3D11PixelShader*        scrgbPs      = nullptr;
        ID3D11PixelShader*        texturePs    = nullptr;
        ID3D11PixelShader*        scrgbPqPs    = nullptr;
        ID3D11PixelShader*        srgbPqPs     = nullptr;
        ID3D11PixelShader*        invertPqPs   = nullptr;
        ID3D11PixelShader*        packPs       = nullptr;
        ID3D11SamplerState*       pointSampler = nullptr;
        ID3D11SamplerState*       linearSampler = nullptr;
        ID3D11BlendState*         alphaBlend   = nullptr;
        ID3D11BlendState*         invertBlend  = nullptr;
        ID3D11BlendState*         invertPqBlend = nullptr;
        ID3D11Buffer*             scrgbParams  = nullptr;
        float                     scrgbScale   = -1.0f;

        ID3D11RenderTargetView*   desktopRtv   = nullptr;
        ID3D11RenderTargetView*   sharedRtv    = nullptr;

        // HDR10 output only: desktop + pointer are composed here in 10-bit PQ,
        // then packed into the CUDA-registered texture.
        bool                      hdrOutput    = false;
        ID3D11Texture2D*          composeTex   = nullptr;
        ID3D11RenderTargetView*   composeRtv   = nullptr;
        ID3D11ShaderResourceView* composeSrv   = nullptr;

        // Shader-readable copy of the duplicated desktop frame.
        ID3D11Texture2D*          frameTex     = nullptr;
        ID3D11ShaderResourceView* frameSrv     = nullptr;
        UINT                      frameW = 0, frameH = 0;
        DXGI_FORMAT               frameFormat  = DXGI_FORMAT_UNKNOWN;

        // Where the desktop lands in the stream picture. A game may switch the
        // display to another mode; the whole desktop is then scaled to fit.
        float                     fitX = 0.0f, fitY = 0.0f, fitScale = 1.0f;

        ID3D11Texture2D*          cursorTex    = nullptr;
        ID3D11ShaderResourceView* cursorSrv    = nullptr;
        ID3D11Texture2D*          cursorXorTex = nullptr;
        ID3D11ShaderResourceView* cursorXorSrv = nullptr;
        UINT                      cursorW = 0, cursorH = 0;
        std::vector<uint8_t>      shapeBuffer;
        bool                      pointerVisible = false;
        POINT                     pointerPos = {0, 0};
        bool                      loggedShape = false;

        bool Ready() const noexcept { return vs && scrgbPs && texturePs && packPs; }

        bool Init(ID3D11Device* device)
        {
            if (Ready()) return true;
            ID3DBlob* vsCode = CompileCaptureShader("FullscreenVS", "vs_5_0");
            ID3DBlob* scrgbCode = CompileCaptureShader("ScRgbToSrgbPS", "ps_5_0");
            ID3DBlob* textureCode = CompileCaptureShader("TexturePS", "ps_5_0");
            bool ok = vsCode && scrgbCode && textureCode &&
                SUCCEEDED(device->CreateVertexShader(vsCode->GetBufferPointer(), vsCode->GetBufferSize(), nullptr, &vs)) &&
                SUCCEEDED(device->CreatePixelShader(scrgbCode->GetBufferPointer(), scrgbCode->GetBufferSize(), nullptr, &scrgbPs)) &&
                SUCCEEDED(device->CreatePixelShader(textureCode->GetBufferPointer(), textureCode->GetBufferSize(), nullptr, &texturePs));
            const auto compilePs = [&](const char* entry, ID3D11PixelShader** shader) {
                ID3DBlob* code = ok ? CompileCaptureShader(entry, "ps_5_0") : nullptr;
                ok = code && SUCCEEDED(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(),
                                                                 nullptr, shader));
                SafeRelease(code);
            };
            compilePs("ScRgbToPqPS", &scrgbPqPs);
            compilePs("SrgbToPqPS", &srgbPqPs);
            compilePs("InvertPqPS", &invertPqPs);
            compilePs("PackRgb10PS", &packPs);
            SafeRelease(vsCode);
            SafeRelease(scrgbCode);
            SafeRelease(textureCode);

            if (ok)
            {
                D3D11_SAMPLER_DESC sd = {};
                sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
                sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
                sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
                sd.MaxLOD = D3D11_FLOAT32_MAX;
                ok = SUCCEEDED(device->CreateSamplerState(&sd, &pointSampler));
                sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
                ok = ok && SUCCEEDED(device->CreateSamplerState(&sd, &linearSampler));
            }
            if (ok)
            {
                D3D11_BLEND_DESC bd = {};
                auto& rt = bd.RenderTarget[0];
                rt.BlendEnable = TRUE;
                rt.SrcBlend = D3D11_BLEND_SRC_ALPHA;
                rt.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
                rt.BlendOp = D3D11_BLEND_OP_ADD;
                rt.SrcBlendAlpha = D3D11_BLEND_ONE;
                rt.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
                rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
                rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
                ok = SUCCEEDED(device->CreateBlendState(&bd, &alphaBlend));

                // src*(1-dst) + dst*(1-src): white inverts, black leaves the pixel.
                rt.SrcBlend = D3D11_BLEND_INV_DEST_COLOR;
                rt.DestBlend = D3D11_BLEND_INV_SRC_COLOR;
                rt.SrcBlendAlpha = D3D11_BLEND_ZERO;
                rt.DestBlendAlpha = D3D11_BLEND_ONE;
                rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN |
                                           D3D11_COLOR_WRITE_ENABLE_BLUE;
                ok = ok && SUCCEEDED(device->CreateBlendState(&bd, &invertBlend));

                // PQ: SDR white - dst, so black turns white and white turns black.
                // The formula above would send black to 10000 nits.
                rt.SrcBlend = D3D11_BLEND_ONE;
                rt.DestBlend = D3D11_BLEND_ONE;
                rt.BlendOp = D3D11_BLEND_OP_SUBTRACT;
                ok = ok && SUCCEEDED(device->CreateBlendState(&bd, &invertPqBlend));
            }
            if (ok)
            {
                D3D11_BUFFER_DESC cb = {};
                cb.ByteWidth = 16;
                cb.Usage = D3D11_USAGE_DEFAULT;
                cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                ok = SUCCEEDED(device->CreateBuffer(&cb, nullptr, &scrgbParams));
            }
            if (!ok)
            {
                Release();
                std::cerr << "[" << LOG_TAG << "] GPU post-processing init FAILED\n";
            }
            return ok;
        }

        bool BindTargets(ID3D11Device* device, ID3D11Texture2D* desktop, ID3D11Texture2D* shared, bool hdr)
        {
            hdrOutput = hdr;
            if (hdr && !composeTex)
            {
                D3D11_TEXTURE2D_DESC td = {};
                desktop->GetDesc(&td);
                if (FAILED(device->CreateTexture2D(&td, nullptr, &composeTex)) ||
                    FAILED(device->CreateRenderTargetView(composeTex, nullptr, &composeRtv)) ||
                    FAILED(device->CreateShaderResourceView(composeTex, nullptr, &composeSrv)))
                {
                    SafeRelease(composeSrv); SafeRelease(composeRtv); SafeRelease(composeTex);
                    return false;
                }
            }
            if (!desktopRtv && desktop && FAILED(device->CreateRenderTargetView(desktop, nullptr, &desktopRtv)))
                return false;
            if (!sharedRtv && shared && FAILED(device->CreateRenderTargetView(shared, nullptr, &sharedRtv)))
                return false;
            return true;
        }

        void Release()
        {
            SafeRelease(cursorXorSrv); SafeRelease(cursorXorTex);
            SafeRelease(cursorSrv);    SafeRelease(cursorTex);
            SafeRelease(frameSrv);     SafeRelease(frameTex);
            SafeRelease(composeSrv);   SafeRelease(composeRtv);  SafeRelease(composeTex);
            SafeRelease(sharedRtv);    SafeRelease(desktopRtv);
            SafeRelease(packPs);       SafeRelease(invertPqPs);
            SafeRelease(srgbPqPs);     SafeRelease(scrgbPqPs);
            SafeRelease(invertPqBlend);
            SafeRelease(scrgbParams);  SafeRelease(invertBlend); SafeRelease(alphaBlend);
            SafeRelease(linearSampler); SafeRelease(pointSampler);
            SafeRelease(texturePs);    SafeRelease(scrgbPs);
            SafeRelease(vs);
            frameW = frameH = cursorW = cursorH = 0;
            frameFormat = DXGI_FORMAT_UNKNOWN;
            fitX = fitY = 0.0f;
            fitScale = 1.0f;
            scrgbScale = -1.0f;
            pointerVisible = false;
            loggedShape = false;
        }

        static void Unbind(ID3D11DeviceContext* ctx)
        {
            ID3D11ShaderResourceView* noSrv = nullptr;
            ID3D11RenderTargetView* noRtv = nullptr;
            ctx->PSSetShaderResources(0, 1, &noSrv);
            ctx->OMSetRenderTargets(1, &noRtv, nullptr);
            ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
        }

        void BeginFullscreenPass(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* target,
                                 float x, float y, float w, float h, ID3D11PixelShader* ps)
        {
            const D3D11_VIEWPORT vp = {x, y, w, h, 0.0f, 1.0f};
            ctx->OMSetRenderTargets(1, &target, nullptr);
            ctx->RSSetViewports(1, &vp);
            ctx->RSSetState(nullptr);
            ctx->IASetInputLayout(nullptr);
            ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ctx->VSSetShader(vs, nullptr, 0);
            ctx->PSSetShader(ps, nullptr, 0);
        }

        // Largest centred rectangle with the desktop's aspect ratio.
        void SetFit(UINT srcW, UINT srcH, UINT outW, UINT outH)
        {
            fitX = fitY = 0.0f;
            fitScale = 1.0f;
            if (srcW == 0 || srcH == 0 || (srcW == outW && srcH == outH)) return;
            fitScale = (std::min)(static_cast<float>(outW) / static_cast<float>(srcW),
                                  static_cast<float>(outH) / static_cast<float>(srcH));
            fitX = std::floor((static_cast<float>(outW) - static_cast<float>(srcW) * fitScale) * 0.5f);
            fitY = std::floor((static_cast<float>(outH) - static_cast<float>(srcH) * fitScale) * 0.5f);
        }

        // Desktop frame -> `desktopRtv` (SDR BGRA8, or 10-bit PQ for HDR output),
        // entirely on the GPU: converts it and scales one that is not stream-sized.
        bool DrawFrame(ID3D11Device* device, ID3D11DeviceContext* ctx, ID3D11Texture2D* src,
                       const D3D11_TEXTURE2D_DESC& srcDesc, UINT outW, UINT outH, float sdrWhiteNits)
        {
            if (!Ready() || !desktopRtv) return false;
            const bool hdr = (srcDesc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT);
            // Same type group as the source, so CopyResource is allowed, but never
            // an _SRGB view: the bytes must pass through unconverted.
            const DXGI_FORMAT format = hdr ? srcDesc.Format : DXGI_FORMAT_B8G8R8A8_UNORM;
            if (!frameTex || frameW != srcDesc.Width || frameH != srcDesc.Height || frameFormat != format)
            {
                SafeRelease(frameSrv);
                SafeRelease(frameTex);
                D3D11_TEXTURE2D_DESC td = {};
                td.Width = srcDesc.Width;
                td.Height = srcDesc.Height;
                td.MipLevels = 1;
                td.ArraySize = 1;
                td.Format = format;
                td.SampleDesc.Count = 1;
                td.Usage = D3D11_USAGE_DEFAULT;
                td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                if (FAILED(device->CreateTexture2D(&td, nullptr, &frameTex)) ||
                    FAILED(device->CreateShaderResourceView(frameTex, nullptr, &frameSrv)))
                {
                    SafeRelease(frameSrv);
                    SafeRelease(frameTex);
                    return false;
                }
                frameW = srcDesc.Width;
                frameH = srcDesc.Height;
                frameFormat = format;
            }

            const float scale = 80.0f / (sdrWhiteNits > 0.0f ? sdrWhiteNits : 80.0f);
            if ((hdr || hdrOutput) && scale != scrgbScale)
            {
                // ITU-R BT.2408 puts SDR white at 203 nits when Windows has no value.
                const float params[4] = {scale, sdrWhiteNits > 0.0f ? sdrWhiteNits : 203.0f, 0.0f, 0.0f};
                ctx->UpdateSubresource(scrgbParams, 0, nullptr, params, 0, 0);
                scrgbScale = scale;
            }

            SetFit(srcDesc.Width, srcDesc.Height, outW, outH);
            const bool scaled = (srcDesc.Width != outW || srcDesc.Height != outH);
            if (fitX > 0.0f || fitY > 0.0f)
            {
                const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
                ctx->ClearRenderTargetView(desktopRtv, black);
            }

            ctx->CopyResource(frameTex, src);
            BeginFullscreenPass(ctx, desktopRtv, fitX, fitY,
                                static_cast<float>(outW) - 2.0f * fitX,
                                static_cast<float>(outH) - 2.0f * fitY,
                                hdrOutput ? (hdr ? scrgbPqPs : srgbPqPs) : (hdr ? scrgbPs : texturePs));
            ctx->PSSetSamplers(0, 1, scaled ? &linearSampler : &pointSampler);
            ctx->PSSetShaderResources(0, 1, &frameSrv);
            ctx->PSSetConstantBuffers(0, 1, &scrgbParams);
            ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
            ctx->Draw(3, 0);
            Unbind(ctx);
            return true;
        }

        // Microsoft Desktop Duplication "Updating the desktop pointer": a
        // non-zero LastMouseUpdateTime carries a new position, a non-zero
        // PointerShapeBufferSize a new shape. Must run while the frame is held.
        void UpdatePointer(ID3D11Device* device, IDXGIOutputDuplication* dup,
                           const DXGI_OUTDUPL_FRAME_INFO& frameInfo)
        {
            if (frameInfo.LastMouseUpdateTime.QuadPart != 0)
            {
                pointerVisible = frameInfo.PointerPosition.Visible != FALSE;
                pointerPos = frameInfo.PointerPosition.Position;
            }
            if (frameInfo.PointerShapeBufferSize == 0 || !dup) return;

            if (shapeBuffer.size() < frameInfo.PointerShapeBufferSize)
                shapeBuffer.resize(frameInfo.PointerShapeBufferSize);
            UINT required = 0;
            DXGI_OUTDUPL_POINTER_SHAPE_INFO info = {};
            if (FAILED(dup->GetFramePointerShape(static_cast<UINT>(shapeBuffer.size()), shapeBuffer.data(),
                                                 &required, &info)))
                return;

            std::vector<uint32_t> color, invert;
            UINT w = 0, h = 0;
            bool anyInvert = false;
            if (!BuildPointerImages(info, shapeBuffer.data(), color, invert, w, h, anyInvert)) return;

            SafeRelease(cursorXorSrv); SafeRelease(cursorXorTex);
            SafeRelease(cursorSrv);    SafeRelease(cursorTex);
            const auto upload = [&](const std::vector<uint32_t>& pixels, ID3D11Texture2D** tex,
                                    ID3D11ShaderResourceView** srv) {
                D3D11_TEXTURE2D_DESC td = {};
                td.Width = w;
                td.Height = h;
                td.MipLevels = 1;
                td.ArraySize = 1;
                td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                td.SampleDesc.Count = 1;
                td.Usage = D3D11_USAGE_IMMUTABLE;
                td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                D3D11_SUBRESOURCE_DATA data = {pixels.data(), w * 4u, 0};
                if (FAILED(device->CreateTexture2D(&td, &data, tex)) ||
                    FAILED(device->CreateShaderResourceView(*tex, nullptr, srv)))
                {
                    SafeRelease(*srv);
                    SafeRelease(*tex);
                }
            };
            upload(color, &cursorTex, &cursorSrv);
            if (anyInvert) upload(invert, &cursorXorTex, &cursorXorSrv);
            cursorW = w;
            cursorH = h;
            if (!loggedShape && cursorSrv)
            {
                loggedShape = true;
                std::cerr << "[" << LOG_TAG << "] GPU pointer active: " << w << "x" << h << " shape type "
                          << info.Type << (anyInvert ? " with inverted pixels" : "") << ", visible="
                          << (pointerVisible ? "yes" : "no") << "\n";
            }
        }

        // Clean desktop + pointer -> the texture CUDA reads.
        void Compose(ID3D11DeviceContext* ctx, ID3D11Texture2D* desktop, ID3D11Texture2D* shared)
        {
            ctx->CopyResource(hdrOutput ? composeTex : shared, desktop);
            DrawPointer(ctx);
            if (!hdrOutput) return;
            D3D11_TEXTURE2D_DESC td = {};
            composeTex->GetDesc(&td);
            BeginFullscreenPass(ctx, sharedRtv, 0.0f, 0.0f, static_cast<float>(td.Width),
                                static_cast<float>(td.Height), packPs);
            ctx->PSSetShaderResources(0, 1, &composeSrv);
            ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
            ctx->Draw(3, 0);
            Unbind(ctx);
        }

        void DrawPointer(ID3D11DeviceContext* ctx)
        {
            ID3D11RenderTargetView* target = hdrOutput ? composeRtv : sharedRtv;
            if (!pointerVisible || !cursorSrv || !target || !Ready()) return;
            BeginFullscreenPass(ctx, target, fitX + static_cast<float>(pointerPos.x) * fitScale,
                                fitY + static_cast<float>(pointerPos.y) * fitScale,
                                static_cast<float>(cursorW) * fitScale,
                                static_cast<float>(cursorH) * fitScale, hdrOutput ? srgbPqPs : texturePs);
            ctx->PSSetConstantBuffers(0, 1, &scrgbParams);
            ctx->PSSetSamplers(0, 1, fitScale != 1.0f ? &linearSampler : &pointSampler);
            const float blendFactor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            ctx->OMSetBlendState(alphaBlend, blendFactor, 0xFFFFFFFFu);
            ctx->PSSetShaderResources(0, 1, &cursorSrv);
            ctx->Draw(3, 0);
            if (cursorXorSrv)
            {
                if (hdrOutput) ctx->PSSetShader(invertPqPs, nullptr, 0);
                ctx->OMSetBlendState(hdrOutput ? invertPqBlend : invertBlend, blendFactor, 0xFFFFFFFFu);
                ctx->PSSetShaderResources(0, 1, &cursorXorSrv);
                ctx->Draw(3, 0);
            }
            Unbind(ctx);
        }
    };
}

namespace nsdk::video
{

// ============================================================================
// NvFBCState (Windows/DXGI-DD) — DXGI Desktop Duplication + CUDA interop state.
// Opaque in the header (struct NvFBCCapture::NvFBCState), identical pattern to
// the Linux NvFBC variant so the class definition is unchanged across platforms.
// ============================================================================
struct NvFBCCapture::NvFBCState
{
    // D3D11 device on the NVIDIA adapter (shares the GPU with the CUDA context).
    ID3D11Device*           d3dDevice  = nullptr;
    ID3D11DeviceContext*    d3dContext = nullptr;

    // The DXGI output (NVIDIA VGX head) we duplicate, and its parent adapter.
    IDXGIOutput*            output     = nullptr;   // AddRef'd
    HMONITOR                monitor    = nullptr;   // for logging only
    wchar_t                 outputDeviceName[32] = {}; // \\.\DISPLAYn (display-mode set)
    int                     outOriginX = 0;          // DesktopCoordinates.left (cursor mapping)
    int                     outOriginY = 0;          // DesktopCoordinates.top

    // DXGI Desktop Duplication object (Sunshine: duplication_t::dup).
    IDXGIOutputDuplication* dup        = nullptr;
    bool                    hasFrame   = false;     // Sunshine: duplication_t::has_frame
    DXGI_FORMAT             captureFormat = DXGI_FORMAT_B8G8R8A8_UNORM;

    // Serializes GrabFrame's CUDA map/copy against DestroySession's CUDA teardown
    // and dup recreation (prevents nvcuda64.dll use-after-free on reconnect).
    std::mutex              mtx;

    // Frame pacing — NvFBC dwTimeoutMs model implemented over AcquireNextFrame:
    //   AcquireNextFrame(timeoutMs) blocks up to one frame period for a freshly
    //   composited desktop frame. On DXGI_ERROR_WAIT_TIMEOUT (static desktop) we
    //   re-emit the last captured surface, so output is a steady target FPS.
    std::chrono::steady_clock::time_point nextFrameDeadline{};
    // NVIDIA Grab60FPS pattern: track end-of-frame time for RESET_WAIT_TIME
    //   wait = WAIT_BASE - (now - lastFrameEndTime)
    std::chrono::steady_clock::time_point lastFrameEndTime{};
    // Smoothed cost of the work performed after AcquireNextFrame returns:
    // D3D copy/cursor composition plus CUDA map/copy. The next acquire timeout
    // reserves this cost so waiting for a static desktop cannot consume the
    // entire frame period before that work begins.
    std::chrono::nanoseconds postAcquireWork{0};
    std::chrono::steady_clock::time_point captureClockStart{}; // monotonic pts origin
    HANDLE                  paceTimer       = nullptr;  // high-res frame pacing (Sunshine 1:1)
    bool                    haveAnyFrame    = false;  // sharedTex holds a valid frame
    uint64_t                lastFrameTimeUs = 0;       // ts of last new desktop frame

    // Cursor-composite dirty tracking (avoid per-tick GDI GetDC overhead).
    int                     lastCursorX     = INT_MIN;
    int                     lastCursorY     = INT_MIN;
    bool                    lastCursorVisible = false;
    bool                    compositedOnce  = false;

    // VDD/IddCx on non-NVIDIA adapter: skip DDA entirely, use GDI BitBlt as the
    // PRIMARY capture path (not fallback). CompositeDesktopGDI captures the VDD
    // head correctly at 60fps — verified on live server. DDA on the NVIDIA device
    // CANNOT see outputs on the IddCx adapter, so AcquireNextFrame would stall.
    bool                    useGdiCapture   = false;

    // GPU-only post-processing: HDR -> SDR conversion and pointer compositing.
    // The format is checked per frame: FP16 is converted here, BGRA8 (SDR
    // desktop, or a game flipping an 8-bit swapchain) is copied.
    GpuPostProcess          gpu;
    float                   sdrWhiteNits      = 0.0f;   // 0 = not in HDR / unknown
    DXGI_FORMAT             lastFrameFormat   = DXGI_FORMAT_UNKNOWN;
    uint32_t                frameFormatChanges = 0;

    // Our registered GPU texture (CUDA reads from it) + linear NVENC buffer.
    // Two-texture model so the cursor can be re-composited every tick without
    // leaving trails on a static desktop:
    //   desktopTex : clean desktop copy (no cursor), updated on new frames.
    //   sharedTex  : desktopTex + cursor, CUDA-registered + GDI-compatible.
    ID3D11Texture2D*        desktopTex         = nullptr; // clean desktop (no cursor)
    ID3D11Texture2D*        sharedTex          = nullptr; // desktop + cursor (CUDA src)
    CUgraphicsResource      cudaResource       = nullptr;
    bool                    resourceRegistered = false;
    CUdeviceptr             linearBuffer       = 0;
    size_t                  linearPitch        = 0;   // width * 4 (BGRA)
    size_t                  linearSize         = 0;   // pitch * height
    uint32_t                registeredW        = 0;
    uint32_t                registeredH        = 0;

    // Desktop (duplication) surface size from DXGI_OUTDUPL_DESC — may differ from
    // the encode size (we copy the overlapping top-left region into sharedTex).
    uint32_t                desktopW           = 0;
    uint32_t                desktopH           = 0;
    uint32_t                scaledFromW        = 0;    // desktop size being scaled; 0 = 1:1
    uint32_t                scaledFromH        = 0;

    uint32_t                frameNumber  = 0;
    uint32_t                grabCalls    = 0;          // GrabFrame() call count (diag)
    std::atomic<uint32_t>   acquiredCount{ 0 };        // S_OK AcquireNextFrame count (diag)
    // S_OK acquires by DXGI_OUTDUPL_FRAME_INFO content: Microsoft documents a
    // pointer-only update as LastPresentTime == 0 && AccumulatedFrames == 0.
    std::atomic<uint32_t>   presentedCount{ 0 };       // LastPresentTime != 0
    std::atomic<uint32_t>   accumulatedOnlyCount{ 0 }; // LastPresentTime == 0, AccumulatedFrames != 0
    std::atomic<uint32_t>   pointerOnlyCount{ 0 };     // both 0
    std::atomic<uint32_t>   timeoutCount{ 0 };         // WAIT_TIMEOUT count (diag)
    std::atomic<uint32_t>   protectedContentCount{ 0 };
    std::atomic<uint32_t>   releaseFailureCount{ 0 };

    // Self-heal throttles (capture thread only). A rebuild that keeps failing, or
    // succeeds and is lost again at once, must neither spin nor log every tick.
    std::chrono::steady_clock::time_point nextDupAttempt{};
    std::chrono::steady_clock::time_point nextCudaSetup{};
    uint32_t                dupAttempts        = 0;    // since the last good AcquireNextFrame
    // The GPU was reset or the display device was restarted. The D3D device and the
    // output are then permanently dead, so RecreateSession replaces both.
    bool                    deviceLost         = false;
    std::chrono::steady_clock::time_point deviceLostSince{};
    std::chrono::steady_clock::time_point nextDeviceReopen{};
    uint32_t                cudaFailures       = 0;    // since the last good CUDA copy

    // 10 s window: desktop updates from DXGI versus frames sent to NVENC.
    std::chrono::steady_clock::time_point rateWindowStart{};
    uint32_t                rateWindowUpdatesBase = 0;
    uint32_t                rateWindowFrames      = 0;
};

// ============================================================================
// Construction / destruction
// ============================================================================
NvFBCCapture::NvFBCCapture(CUcontext cudaCtx) : m_cudaCtx(cudaCtx) {}
NvFBCCapture::~NvFBCCapture() { Terminate(); }

// ============================================================================
// Init — single-phase (everything on the calling thread). CUDA ctx must be current.
// ============================================================================
bool NvFBCCapture::Init(uint32_t width, uint32_t height, uint32_t fps)
{
    if (m_initialized.load()) { std::cerr << "[" << LOG_TAG << "] Already initialized\n"; return false; }
    m_captureWidth = width; m_captureHeight = height; m_targetFPS = fps;
    std::cerr << "[" << LOG_TAG << "] Init DXGI-DD: " << width << "x" << height << " @ " << fps << " fps\n";
    if (!LoadNvFBCLibrary())  return false;
    if (!CreateNvFBCHandle()) return false;
    if (!m_state->useGdiCapture)
    {
        if (!CreateCaptureSession()) return false;
    }
    if (!SetupCudaCapture())  return false;
    m_initialized.store(true);
    return true;
}

// ============================================================================
// Phase 1 (main thread): create D3D11 device, pick the NVIDIA output.
// ============================================================================
bool NvFBCCapture::LoadAndCheckStatus(uint32_t width, uint32_t height, uint32_t fps)
{
    if (m_initialized.load()) return false;
    m_captureWidth = width; m_captureHeight = height; m_targetFPS = fps;
    std::cerr << "[" << LOG_TAG << "] LoadAndCheckStatus: " << width << "x" << height << " @ " << fps << " fps\n";
    if (!LoadNvFBCLibrary())  return false;
    if (!CreateNvFBCHandle()) return false;
    // Duplication + CUDA setup deferred to the capture thread (CUDA ctx current there).
    m_contextReleased.store(true);
    return true;
}

// ============================================================================
// Phase 2 (capture thread, CUDA ctx current): start duplication + register CUDA.
// ============================================================================
bool NvFBCCapture::InitOnCaptureThread()
{
    if (m_initialized.load()) return true;
    if (!m_state || !m_state->d3dDevice) return false;
    if (!BindContext()) { std::cerr << "[" << LOG_TAG << "] BindContext failed\n"; return false; }

    // Sunshine display_base_t::capture() 1:1 — keep the display awake for the whole
    // capture session. On a headless NVIDIA vGPU virtual display there is no
    // physical monitor, so Windows can put the display into a low-power state and
    // DWM stops presenting; IDXGIOutputDuplication::AcquireNextFrame() then returns
    // DXGI_ERROR_WAIT_TIMEOUT forever and the stream freezes on the last frame
    // (the exact "static image after the first few frames" symptom). ES_DISPLAY_REQUIRED
    // signals the display is in use so it never sleeps; ES_CONTINUOUS makes it sticky
    // for the life of this thread. Sunshine resets to ES_CONTINUOUS on teardown.
    SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);

    // RESILIENCE: DuplicateOutput can transiently fail (E_ACCESSDENIED while a
    // previous duplication has not released the output, or during a topology/
    // mode change on the vGPU head). Sunshine retries twice with a 200ms sleep
    // inside duplication_t::init(); we wrap that in a few more attempts so a
    // brief race at session start does not leave a permanent black screen.
    bool sessionOk = false;
    if (m_state->useGdiCapture)
    {
        // GDI-path: no DDA duplication needed. sharedTex is created on-demand in GrabFrame.
        sessionOk = true;
    }
    else
    {
        for (int attempt = 1; attempt <= 5 && !sessionOk; ++attempt)
        {
            if (CreateCaptureSession()) { sessionOk = true; break; }
            std::cerr << "[" << LOG_TAG << "] CreateCaptureSession attempt " << attempt
                      << "/5 failed; tearing down and retrying in 500ms\n";
            DestroySession();
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
        }
    }
    if (!sessionOk)
    {
        std::cerr << "[" << LOG_TAG << "] CreateCaptureSession failed after 5 attempts\n";
        return false;
    }
    if (!SetupCudaCapture())     return false;
    m_initialized.store(true);
    std::cerr << "[" << LOG_TAG << "] DXGI-DD capture ready on capture thread: "
              << m_captureWidth << "x" << m_captureHeight << "\n";
    return true;
}

static constexpr auto kDeviceLostLimit    = std::chrono::seconds(20);
static constexpr UINT kDeviceLostExitCode = 70;

// DXGI reports a restarted display device through DuplicateOutput alone; a GPU reset
// also shows in GetDeviceRemovedReason.
static void NoteDeviceLoss(bool& lost, std::chrono::steady_clock::time_point& since,
                           ID3D11Device* device, HRESULT status)
{
    if (lost) return;
    const HRESULT reason = device->GetDeviceRemovedReason();
    if (status != DXGI_ERROR_DEVICE_REMOVED && status != DXGI_ERROR_DEVICE_RESET && reason == S_OK) return;
    lost = true;
    since = std::chrono::steady_clock::now();
    std::cerr << "[" << LOG_TAG << "] graphics device lost (0x" << std::hex << status << ", reason 0x" << reason
              << std::dec << "); replacing it\n";
}

// D3D11 device on the NVIDIA adapter. Always starts from a new DXGI factory: an old
// one keeps the display list it was created with.
static bool CreateNvidiaDevice(ID3D11Device*& device, ID3D11DeviceContext*& context)
{
    IDXGIFactory1* factory = nullptr;
    HRESULT hr = CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory));
    if (FAILED(hr) || !factory) { std::cerr << "[" << LOG_TAG << "] CreateDXGIFactory1 failed: 0x" << std::hex << hr << std::dec << "\n"; return false; }

    IDXGIAdapter1* adapter = nullptr;
    IDXGIAdapter1* nvidiaAdapter = nullptr;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i)
    {
        DXGI_ADAPTER_DESC1 desc = {};
        adapter->GetDesc1(&desc);
        if (desc.VendorId == 0x10DE) { nvidiaAdapter = adapter; break; }  // NVIDIA
        adapter->Release();
    }
    if (!nvidiaAdapter) { std::cerr << "[" << LOG_TAG << "] No NVIDIA adapter via DXGI\n"; factory->Release(); return false; }

    // BGRA_SUPPORT for B8G8R8A8 desktop textures (matches NV_ENC_BUFFER_FORMAT_ARGB).
    const D3D_FEATURE_LEVEL want[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
    D3D_FEATURE_LEVEL got = D3D_FEATURE_LEVEL_11_0;
    hr = D3D11CreateDevice(nvidiaAdapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                           D3D11_CREATE_DEVICE_BGRA_SUPPORT, want, 2, D3D11_SDK_VERSION,
                           &device, &got, &context);
    nvidiaAdapter->Release();
    factory->Release();
    if (FAILED(hr) || !device) { std::cerr << "[" << LOG_TAG << "] D3D11CreateDevice failed: 0x" << std::hex << hr << std::dec << "\n"; return false; }

    std::cerr << "[" << LOG_TAG << "] D3D11 device on NVIDIA adapter (FL "
              << ((got >> 12) & 0xF) << "." << ((got >> 8) & 0xF) << ")\n";
    return true;
}

// ============================================================================
// LoadNvFBCLibrary — create the D3D11 device on the NVIDIA adapter.
// (Named for cross-platform interface parity with the Linux backend.)
// ============================================================================
bool NvFBCCapture::LoadNvFBCLibrary()
{
    m_state = std::make_unique<NvFBCState>();
    m_state->paceTimer = CreatePaceTimer();   // high-res frame pacing (Sunshine 1:1)

    // ── Window station setup (enterprise Scheduled-Task / service launch fix) ──
    // When the process is launched via Scheduled Task or service injection
    // (rather than a direct interactive logon), the process inherits the service's
    // window station which has no access to WinSta0 (the interactive desktop
    // station). DuplicateOutput → E_ACCESSDENIED because the capture thread can't
    // open the input desktop. Fix: explicitly open WinSta0 and assign it to this
    // process on the main thread, before any capture thread work.
    // See: Microsoft docs "Window Stations and Desktops", "Desktop Security and
    // Access Rights". OpenWindowStation requires WINSTA_ALL_ACCESS.
    {
        HWINSTA hCur = GetProcessWindowStation();
        char wsName[256] = {}; DWORD wsLen = 0;
        GetUserObjectInformationA(hCur, UOI_NAME, wsName, sizeof(wsName), &wsLen);
        std::cerr << "[" << LOG_TAG << "] Current window station: " << wsName << "\n";

        // Only reassign if not already on WinSta0\Default
        if (_stricmp(wsName, "WinSta0") != 0)
        {
            HWINSTA hWinSta = OpenWindowStationA("WinSta0", FALSE,
                WINSTA_ACCESSCLIPBOARD | WINSTA_ACCESSGLOBALATOMS | WINSTA_CREATEDESKTOP |
                WINSTA_ENUMDESKTOPS | WINSTA_ENUMERATE | WINSTA_EXITWINDOWS |
                WINSTA_READATTRIBUTES | WINSTA_READSCREEN | WINSTA_WRITEATTRIBUTES);
            if (hWinSta)
            {
                if (SetProcessWindowStation(hWinSta))
                {
                    std::cerr << "[" << LOG_TAG << "] SetProcessWindowStation(WinSta0) OK\n";
                    // Keep handle open — process must hold it while alive.
                    // Old handle deliberately not closed to avoid resource issues.
                }
                else
                {
                    std::cerr << "[" << LOG_TAG << "] SetProcessWindowStation failed: " << GetLastError() << "\n";
                    CloseWindowStation(hWinSta);
                }
            }
            else
            {
                std::cerr << "[" << LOG_TAG << "] OpenWindowStation(WinSta0) failed: " << GetLastError()
                          << " (capture may fail on Scheduled Task / service launch)\n";
            }
        }

        // Also set the thread desktop to Default on the main thread.
        HDESK hDesk = OpenDesktopA("Default", 0, FALSE, GENERIC_ALL);
        if (hDesk)
        {
            SetThreadDesktop(hDesk);
            CloseDesktop(hDesk);
            std::cerr << "[" << LOG_TAG << "] SetThreadDesktop(Default) OK\n";
        }
        else
            std::cerr << "[" << LOG_TAG << "] OpenDesktop(Default) failed: " << GetLastError() << "\n";
    }

    return CreateNvidiaDevice(m_state->d3dDevice, m_state->d3dContext);
}

// ============================================================================
// CreateNvFBCHandle — pick the NVIDIA VGX output (IDXGIOutput).
// ============================================================================
bool NvFBCCapture::CreateNvFBCHandle()
{
    if (!m_state || !m_state->d3dDevice) return false;

    // NOTE: Sunshine's SunshineService runs as LocalSystem (Session 0) and calls
    // syncThreadDesktop()+DuplicateOutput from that context. Session-0 guard removed:
    // when running as SYSTEM with WinSta0 reassigned (done in LoadNvFBCLibrary), DXGI
    // Desktop Duplication works correctly. The old guard was blocking the SYSTEM path.
    DWORD sessionId = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &sessionId);
    std::cerr << "[" << LOG_TAG << "] Session " << sessionId
              << (sessionId == 0 ? " (SYSTEM/LocalSystem — WinSta0 must be set)" : " (interactive)") << "\n";

    // Get the NVIDIA adapter from the D3D11 device, then enumerate its outputs.
    IDXGIDevice* dxgiDevice = nullptr;
    if (FAILED(m_state->d3dDevice->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgiDevice))))
        return false;
    IDXGIAdapter* dxgiAdapter = nullptr;
    HRESULT hr = dxgiDevice->GetAdapter(&dxgiAdapter);
    dxgiDevice->Release();
    if (FAILED(hr)) return false;

    // Pick the NVIDIA adapter's output to capture. Sunshine selects an attached
    // output that it can actually duplicate at the target (test_dxgi_duplication);
    // it does NOT blindly take the first attached head. On the vGPU VM there are
    // two attached heads: the vGPU's own head (NVIDIA VGX, 60 Hz only; it was limited to
    // 1920x1020 only while nv_virtual_display forced its EDID) and the dedicated
    // virtual display head (\\.\DISPLAY6 @ 1920x1080, already the encode size).
    // We therefore prefer, deterministically, the attached head whose NATIVE
    // resolution already equals the encode resolution (m_captureWidth/Height) so
    // there is no modeset (no BADMODE), the stream is full-screen 1:1, and making
    // that head primary maps absolute mouse coords 1:1 onto the frame. Falling back
    // to the first attached head only if no exact-size head exists.
    IDXGIOutput* chosen = nullptr;
    DXGI_OUTPUT_DESC chosenDesc = {};
    IDXGIOutput* firstAttached = nullptr;
    DXGI_OUTPUT_DESC firstAttachedDesc = {};
    IDXGIOutput* output = nullptr;
    for (UINT o = 0; dxgiAdapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; ++o)
    {
        DXGI_OUTPUT_DESC od = {};
        output->GetDesc(&od);
        char devName[64] = {};
        WideCharToMultiByte(CP_UTF8, 0, od.DeviceName, -1, devName, sizeof(devName), nullptr, nullptr);
        const RECT& r = od.DesktopCoordinates;
        const uint32_t ow = static_cast<uint32_t>(r.right - r.left);
        const uint32_t oh = static_cast<uint32_t>(r.bottom - r.top);
        std::cerr << "[" << LOG_TAG << "]   NVIDIA output[" << o << "] " << devName
                  << " attached=" << (od.AttachedToDesktop ? "YES" : "no")
                  << " (" << ow << "x" << oh << ")"
                  << " origin=(" << r.left << "," << r.top << ")"
                  << (od.AttachedToDesktop && r.left == 0 && r.top == 0 ? " [PRIMARY]" : "") << "\n";
        if (!od.AttachedToDesktop) { output->Release(); continue; }

        const bool exactEncodeSize = (m_captureWidth != 0 && m_captureHeight != 0 &&
                                      ow == m_captureWidth && oh == m_captureHeight);
        if (exactEncodeSize && !chosen)
        {
            chosen = output;          // dedicated virtual head — exact encode size
            chosenDesc = od;
            std::cerr << "[" << LOG_TAG << "]   -> selected " << devName
                      << " (matches encode " << m_captureWidth << "x" << m_captureHeight << ")\n";
            continue;                 // keep ref (AddRef'd by EnumOutputs)
        }
        if (!firstAttached)
        {
            firstAttached = output;   // fallback candidate — keep ref
            firstAttachedDesc = od;
            continue;
        }
        output->Release();
    }
    dxgiAdapter->Release();

    // No exact-size head -> fall back to the first attached head (legacy behavior).
    if (!chosen && firstAttached)
    {
        chosen = firstAttached;
        chosenDesc = firstAttachedDesc;
        firstAttached = nullptr;
        char fb[64] = {};
        WideCharToMultiByte(CP_UTF8, 0, chosenDesc.DeviceName, -1, fb, sizeof(fb), nullptr, nullptr);
        std::cerr << "[" << LOG_TAG << "]   -> no exact encode-size head; falling back to first attached "
                  << fb << "\n";
    }
    if (firstAttached) firstAttached->Release();   // unused fallback candidate

    if (!chosen)
    {
        // ── VDD on non-NVIDIA adapter (IddCx indirect display) ──────────────────
        // The NVIDIA adapter has no attached output, but the Virtual Display Driver
        // may be active on its own IddCx adapter. In this case DDA on the NVIDIA
        // device can NEVER see VDD frames (cross-adapter). Instead of aborting, we
        // switch to GDI BitBlt capture (CompositeDesktopGDI) which reads the live
        // composited primary desktop regardless of which adapter owns it. This path
        // is verified at 60fps on the live server.
        //
        // First, try to make the VDD the sole primary display via CCD target-name
        // matching (ActivateSoleDisplayByTargetName). If that fails (VDD not found
        // or CCD error), fall through and capture whatever is currently primary.
        std::cerr << "[" << LOG_TAG << "] NVIDIA adapter has NO output attached — checking for VDD on another adapter\n";
        DiagnoseAllOutputs();

        // Attempt to activate the VDD as the sole display (non-fatal if it fails).
        std::wstring vddGdiName;
        const std::vector<std::wstring> vddNames = { L"Virtual Display", L"MTT", L"Idd" };
        if (nsdk::video::win::ActivateSoleDisplayByTargetName(vddNames, vddGdiName))
        {
            char vddNameA[128] = {};
            WideCharToMultiByte(CP_UTF8, 0, vddGdiName.c_str(), -1, vddNameA, sizeof(vddNameA), nullptr, nullptr);
            std::cerr << "[" << LOG_TAG << "] VDD activated as sole display: " << vddNameA << "\n";
            std::this_thread::sleep_for(std::chrono::milliseconds(500)); // let topology settle
        }
        else
        {
            std::cerr << "[" << LOG_TAG << "] ActivateSoleDisplayByTargetName failed (non-fatal); "
                      << "will GDI-capture whatever display is currently primary\n";
        }

        if (!GdiCaptureAllowed())
        {
            std::cerr << "[" << LOG_TAG << "] No NVIDIA-attached output to duplicate. GPU capture needs the "
                         "virtual display rendered by the NVIDIA adapter (vdd_settings.xml <gpu>); set "
                         "NIMBUS_ALLOW_GDI_CAPTURE=1 to accept CPU GDI capture instead\n";
            return false;
        }

        // Operator opted in to GDI-primary capture. The D3D11 device (NVIDIA) is
        // still used for the sharedTex + CUDA interop — GDI writes directly into
        // it via IDXGISurface1::GetDC. No DDA duplication needed.
        m_state->useGdiCapture = true;
        m_state->outOriginX = 0;
        m_state->outOriginY = 0;

        // We still need outputDeviceName for logging; grab the VDD or primary name.
        if (!vddGdiName.empty())
            wcsncpy_s(m_state->outputDeviceName, vddGdiName.c_str(), _TRUNCATE);
        else
        {
            // Use whatever is currently primary (origin 0,0).
            DISPLAY_DEVICEW dd = {}; dd.cb = sizeof(dd);
            for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); ++i)
            {
                if (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE)
                { wcsncpy_s(m_state->outputDeviceName, dd.DeviceName, _TRUNCATE); break; }
                dd.cb = sizeof(dd);
            }
        }

        if (m_captureWidth == 0 || m_captureHeight == 0)
        { m_captureWidth = 1920; m_captureHeight = 1080; } // sensible default

        char outDev[64] = {};
        WideCharToMultiByte(CP_UTF8, 0, m_state->outputDeviceName, -1, outDev, sizeof(outDev), nullptr, nullptr);
        std::cerr << "[" << LOG_TAG << "] GDI capture mode enabled — target: " << outDev
                  << " (" << m_captureWidth << "x" << m_captureHeight << ")\n";
        return true;
    }

    m_state->output  = chosen;        // owns the reference
    m_state->monitor = chosenDesc.Monitor;
    wcsncpy_s(m_state->outputDeviceName, chosenDesc.DeviceName, _TRUNCATE);
    m_state->outOriginX = chosenDesc.DesktopCoordinates.left;
    m_state->outOriginY = chosenDesc.DesktopCoordinates.top;

    uint32_t w = static_cast<uint32_t>(chosenDesc.DesktopCoordinates.right  - chosenDesc.DesktopCoordinates.left);
    uint32_t h = static_cast<uint32_t>(chosenDesc.DesktopCoordinates.bottom - chosenDesc.DesktopCoordinates.top);
    if (m_captureWidth == 0 || m_captureHeight == 0) { m_captureWidth = w; m_captureHeight = h; }

    // FULLSCREEN + INPUT FIX: make the captured NVIDIA VGX output the PRIMARY
    // display at origin (0,0) with the encode resolution. This single modeset
    // fixes three things at once for the enterprise single-display VM:
    //   1. Fullscreen: desktop == encode size (no black strip from 1920x1020).
    //   2. Cursor origin: the captured output sits at (0,0) so cursor screen
    //      coords map 1:1 onto the frame.
    //   3. Input mapping: WinMouseInjector uses MOUSEEVENTF_ABSOLUTE which
    //      normalizes 0..65535 across the PRIMARY monitor — making the captured
    //      output primary guarantees client clicks land on the streamed display
    //      (this is the root cause of "input not working" when the VGX head was
    //      not the primary monitor).
    // Must run BEFORE DuplicateOutput (a modeset invalidates an active dup).
    const bool needModeset = (w != m_captureWidth || h != m_captureHeight);
    if (m_state->outputDeviceName[0])
    {
        // (A) Make the captured NVIDIA VGX output the desktop PRIMARY using the
        // modern Windows CCD API — a 1:1 port of Sunshine/libdisplaydevice
        // WinDisplayDevice::setAsPrimary (DisplayConfigWin.cpp). This shifts the
        // target's source-mode origin to (0,0) (= primary), shifts the others to
        // keep their layout, and persists the choice (SDC_SAVE_TO_DATABASE) so the
        // VGX head is primary on every session. Replaces the legacy
        // ChangeDisplaySettingsEx(CDS_SET_PRIMARY) path, which did not persist
        // robustly and is not Sunshine's mechanism.
        // (A0) Collapse the desktop to a SINGLE head — the captured VDD — by
        // deactivating every other attached head (the native NVIDIA vGPU head).
        // On an IddCx Virtual Display, Desktop Duplication only delivers fresh
        // frames when DWM is actively presenting to that head; with a second head
        // attached DWM composits the VDD lazily and AcquireNextFrame never flips
        // (the "static image"). Making the VDD the sole head is exactly Sunshine's
        // single-VDD topology and the product's "VDD primary, one display" goal.
        // Must run BEFORE DuplicateOutput (topology change invalidates an active dup).
        if (nsdk::video::win::MakeSoleDisplay(m_state->outputDeviceName))
            std::this_thread::sleep_for(std::chrono::milliseconds(500)); // let topology settle

        if (nsdk::video::win::SetPrimaryDisplay(m_state->outputDeviceName))
        {
            m_state->outOriginX = 0;
            m_state->outOriginY = 0;
            std::this_thread::sleep_for(std::chrono::milliseconds(400)); // let CCD settle
        }
        else
        {
            std::cerr << "[" << LOG_TAG << "] SetPrimaryDisplay(CCD) failed; "
                      << "capturing native at origin " << m_state->outOriginX << ","
                      << m_state->outOriginY << "\n";
        }

        // (B) Ensure the encode resolution. CCD setAsPrimary only moves the
        // origin; it does not change the mode. A resolution-only modeset
        // (no CDS_SET_PRIMARY — primary is already handled in (A)) aligns the
        // desktop to the encode size so the stream is full-screen 1:1.
        if (needModeset)
        {
            DEVMODEW dm = {}; dm.dmSize = sizeof(dm);
            dm.dmPelsWidth  = m_captureWidth;
            dm.dmPelsHeight = m_captureHeight;
            dm.dmFields     = DM_PELSWIDTH | DM_PELSHEIGHT;
            LONG cds = ChangeDisplaySettingsExW(m_state->outputDeviceName, &dm, nullptr,
                                                CDS_UPDATEREGISTRY | CDS_GLOBAL, nullptr);
            std::cerr << "[" << LOG_TAG << "] resolution modeset " << m_captureWidth << "x"
                      << m_captureHeight << " (from " << w << "x" << h << ") rc=" << cds
                      << (cds == DISP_CHANGE_SUCCESSFUL ? " OK" : "") << "\n";
            if (cds == DISP_CHANGE_SUCCESSFUL)
                std::this_thread::sleep_for(std::chrono::milliseconds(300));
        }
    }

    std::cerr << "[" << LOG_TAG << "] Capturing NVIDIA VGX output: desktop " << w << "x" << h
              << " (encode " << m_captureWidth << "x" << m_captureHeight << ")\n";
    return true;
}

void NvFBCCapture::DiagnoseAllOutputs()
{
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) || !factory) return;
    IDXGIAdapter1* adapter = nullptr;
    for (UINT a = 0; factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; ++a)
    {
        std::string name = AdapterName(adapter);
        bool any = false;
        IDXGIOutput* output = nullptr;
        for (UINT o = 0; adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; ++o)
        {
            any = true;
            DXGI_OUTPUT_DESC od = {};
            output->GetDesc(&od);
            char dn[64] = {};
            WideCharToMultiByte(CP_UTF8, 0, od.DeviceName, -1, dn, sizeof(dn), nullptr, nullptr);
            const RECT& r = od.DesktopCoordinates;
            std::cerr << "[" << LOG_TAG << "]   adapter[" << a << "] '" << name << "' output[" << o << "] "
                      << dn << " attached=" << (od.AttachedToDesktop ? "YES" : "no")
                      << " (" << (r.right - r.left) << "x" << (r.bottom - r.top) << ")\n";
            output->Release();
        }
        if (!any) std::cerr << "[" << LOG_TAG << "]   adapter[" << a << "] '" << name << "' has NO outputs (headless)\n";
        adapter->Release();
    }
    factory->Release();
}

// ============================================================================
// SyncThreadDesktop — Sunshine platf::syncThreadDesktop() 1:1 + window station
//   setup for service-launched processes.
//
// When the process is launched from a service/task scheduler context (not a
// direct interactive logon), the calling thread may not have the process window
// station set to WinSta0. OpenInputDesktop then fails with ERROR_ACCESS_DENIED
// (error 5) because the thread has no access to the interactive desktop.
//
// Solution (Sunshine 1:1 + Windows service pattern):
//   1. OpenWindowStation("WinSta0", ..., WINSTA_ALL_ACCESS) to get the
//      interactive window station.
//   2. SetProcessWindowStation(hWinSta) so the process now has access to
//      WinSta0 and its desktops.
//   3. OpenInputDesktop(DF_ALLOWOTHERACCOUNTHOOK, FALSE, GENERIC_ALL) to get
//      the current input desktop (Default, Winlogon, etc.).
//   4. SetThreadDesktop(hDesk) to bind this thread to the current desktop.
//   5. CloseDesktop + CloseWindowStation — Sunshine closes immediately after set.
//
// Sunshine itself runs as SunshineService (an SCM service) which has WinSta0
// access via the service configuration. For our Scheduled-Task-launched
// process, we must grant it manually the first time.
//
// Source: .sunshine-ref/src/platform/windows/misc.cpp (syncThreadDesktop)
// Source: Microsoft docs — Desktop Access, Window Station Objects
static void SyncThreadDesktop()
{
    // Step 1: Open the interactive window station (WinSta0) — the station that
    // owns the physical console desktop. Processes launched by services/tasks
    // don't inherit this unless explicitly set.
    HWINSTA hWinSta = OpenWindowStationA("WinSta0", FALSE,
        WINSTA_ACCESSCLIPBOARD | WINSTA_ACCESSGLOBALATOMS | WINSTA_CREATEDESKTOP |
        WINSTA_ENUMDESKTOPS | WINSTA_ENUMERATE | WINSTA_EXITWINDOWS |
        WINSTA_READATTRIBUTES | WINSTA_READSCREEN | WINSTA_WRITEATTRIBUTES);
    if (hWinSta)
    {
        // Step 2: Assign this window station to our process so that all subsequent
        // desktop opens work against WinSta0.
        SetProcessWindowStation(hWinSta);
        // Note: don't close hWinSta here — the process must hold the handle as
        // long as it runs. Store in a static to keep it alive.
        static HWINSTA s_hWinSta = nullptr;
        if (s_hWinSta) CloseWindowStation(s_hWinSta);
        s_hWinSta = hWinSta;
    }
    else
    {
        const DWORD err = GetLastError();
        static std::atomic<uint32_t> s_failures{0};
        const uint32_t n = s_failures.fetch_add(1) + 1;
        if (n <= 5 || (n % 200) == 0)
            std::cerr << "[" << LOG_TAG << "] OpenWindowStation(WinSta0) failed: " << err << " (x" << n << ")\n";
    }

    // Step 3+4: open the current input desktop and bind this thread to it.
    //
    // This deliberately does NOT close the handle straight after binding.
    // CloseDesktop is documented to fail while a thread in the process is using
    // the handle, and SetThreadDesktop is what makes the thread use it, so the
    // close-immediately form leaks one handle per call. This function runs in
    // the capture loop, so that leak is unbounded. BindThreadToInputDesktop
    // keeps exactly one live handle per thread and releases the previous one
    // only after the thread has been moved off it.
    BindThreadToInputDesktop();
}

// ============================================================================
// CreateCaptureSession — Sunshine duplication_t::init() 1:1.
//   syncThreadDesktop() then IDXGIOutput5::DuplicateOutput1 (FP16, BGRA8) with
//   IDXGIOutput1::DuplicateOutput fallback, retry 2x/200ms; then read
//   DXGI_OUTDUPL_DESC for the desktop size.
//   Also (re)creates our registered sharedTex at the encode size.
// ============================================================================
bool NvFBCCapture::CreateCaptureSession()
{
    if (!m_state || !m_state->d3dDevice || !m_state->output) return false;

    // An earlier attempt can fail after DuplicateOutput succeeded (texture
    // creation); drop its duplication instead of overwriting the pointer.
    SafeRelease(m_state->dup);
    m_state->hasFrame = false;

    // Mid-stream (haveAnyFrame) the caller re-sends the last desktop and retries,
    // so one attempt without sleeping keeps the frame cadence.
    const int attempts = m_state->haveAnyFrame ? 1 : 2;
    const uint32_t attemptNumber = ++m_state->dupAttempts;
    const bool verbose = attemptNumber <= 5 || (attemptNumber % 200) == 0;

    HRESULT status = E_FAIL;
    bool usedDuplicateOutput1 = false;

    // --- Path A: IDXGIOutput5::DuplicateOutput1 (preferred) ---
    {
        IDXGIOutput5* output5 = nullptr;
        if (SUCCEEDED(m_state->output->QueryInterface(__uuidof(IDXGIOutput5), reinterpret_cast<void**>(&output5))) && output5)
        {
            // FP16 is listed so an HDR desktop always arrives in its own scRGB
            // format and every frame takes the ScRgbToSrgbPS path. With BGRA8
            // alone, DXGI alternated between its 8-bit conversion and raw FP16
            // frames while the mouse moved; the two conversions differ, and
            // the stream flickered. SDR desktops still arrive as BGRA8.
            const DXGI_FORMAT supportedFormats[] = { DXGI_FORMAT_R16G16B16A16_FLOAT,
                                                     DXGI_FORMAT_B8G8R8A8_UNORM };
            const UINT numSupportedFormats = 2;
            for (int x = 0; x < attempts; ++x)
            {
                SyncThreadDesktop();  // Sunshine 1:1: re-bind to live input desktop before each attempt
                status = output5->DuplicateOutput1(m_state->d3dDevice, 0,
                                                   numSupportedFormats,
                                                   supportedFormats, &m_state->dup);
                if (SUCCEEDED(status)) break;
                if (x + 1 < attempts) std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
            output5->Release();
            usedDuplicateOutput1 = SUCCEEDED(status) && m_state->dup;
            if (!usedDuplicateOutput1)
            {
                NoteDeviceLoss(m_state->deviceLost, m_state->deviceLostSince, m_state->d3dDevice, status);
                // No DuplicateOutput fallback here (Sunshine display_base.cpp): this
                // path races refresh-rate changes, and DuplicateOutput always
                // converts HDR to BGRA8 itself, reintroducing the mixed-conversion
                // flicker until the next ACCESS_LOST. Callers retry next tick.
                if (verbose)
                    std::cerr << "[" << LOG_TAG << "] DuplicateOutput1 failed: 0x" << std::hex << status << std::dec
                              << " (attempt " << attemptNumber << ", will retry)\n";
                return false;
            }
        }
        else
        {
            std::cerr << "[" << LOG_TAG << "] IDXGIOutput5 unavailable; using IDXGIOutput1::DuplicateOutput\n";
        }
    }

    // --- Path B: IDXGIOutput1::DuplicateOutput (fallback; desktop format) ---
    if (FAILED(status) || !m_state->dup)
    {
        IDXGIOutput1* output1 = nullptr;
        if (FAILED(m_state->output->QueryInterface(__uuidof(IDXGIOutput1), reinterpret_cast<void**>(&output1))) || !output1)
        { std::cerr << "[" << LOG_TAG << "] QI IDXGIOutput1 failed\n"; return false; }
        for (int x = 0; x < attempts; ++x)
        {
            SyncThreadDesktop();  // Sunshine 1:1: re-bind to live input desktop before each attempt
            status = output1->DuplicateOutput(m_state->d3dDevice, &m_state->dup);
            if (SUCCEEDED(status)) break;
            if (x + 1 < attempts) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        output1->Release();
        if (FAILED(status) || !m_state->dup)
        {
            NoteDeviceLoss(m_state->deviceLost, m_state->deviceLostSince, m_state->d3dDevice, status);
            if (verbose)
                std::cerr << "[" << LOG_TAG << "] DuplicateOutput failed: 0x" << std::hex << status << std::dec
                          << " (attempt " << attemptNumber << ")\n";
            return false;
        }
    }

    // Read the duplication description for the actual desktop resolution/format.
    DXGI_OUTDUPL_DESC dupDesc = {};
    m_state->dup->GetDesc(&dupDesc);
    m_state->desktopW      = dupDesc.ModeDesc.Width;
    m_state->desktopH      = dupDesc.ModeDesc.Height;
    m_state->captureFormat = dupDesc.ModeDesc.Format;
    if (verbose)
        std::cerr << "[" << LOG_TAG << "] DuplicateOutput OK: desktop " << m_state->desktopW << "x" << m_state->desktopH
                  << " fmt=" << static_cast<int>(m_state->captureFormat)
                  << " refresh=" << (dupDesc.ModeDesc.RefreshRate.Denominator
                                     ? (dupDesc.ModeDesc.RefreshRate.Numerator / dupDesc.ModeDesc.RefreshRate.Denominator) : 0)
                  << "Hz rot=" << static_cast<int>(dupDesc.Rotation) << "\n";

    // HDR desktops are captured on the GPU too: FP16 scRGB frames are converted
    // to SDR BGRA8 by ScRgbToSrgbPS. A bitwise copy into the BGRA8 desktopTex
    // would violate D3D11's compatible-format rule, and GDI would read every
    // frame back through the CPU.
    m_state->lastFrameFormat = DXGI_FORMAT_UNKNOWN;
    m_state->frameFormatChanges = 0;
    m_state->sdrWhiteNits = 0.0f;
    if (!IsBgra8CaptureFormat(m_state->captureFormat))
    {
        m_state->sdrWhiteNits = QuerySdrWhiteNits(m_state->outputDeviceName);
        if (verbose)
            std::cerr << "[" << LOG_TAG << "] HDR desktop (format " << static_cast<int>(m_state->captureFormat)
                      << ", DuplicateOutput1=" << (usedDuplicateOutput1 ? "yes" : "no")
                      << (m_hdrOutput ? "); kept as HDR10, SDR white " : "); converting to SDR on the GPU, SDR white ")
                      << ""
                      << (m_state->sdrWhiteNits > 0.0f ? m_state->sdrWhiteNits : 80.0f) << " nits\n";
    }

    if (m_captureWidth == 0 || m_captureHeight == 0)
    { m_captureWidth = m_state->desktopW; m_captureHeight = m_state->desktopH; }

    const bool hdrOutput = m_hdrOutput;

    // Our own textures at the ENCODE size (BGRA8, or 10-bit for HDR output).
    //   desktopTex : clean desktop copy (no cursor). AcquireNextFrame's desktop
    //                image is copied into its overlapping top-left region.
    //   sharedTex  : CUDA-registered source = desktopTex + the OS cursor drawn
    //                via GDI each tick. GDI_COMPATIBLE + RENDER_TARGET are the
    //                Microsoft-documented requirements for IDXGISurface1::GetDC.
    if (!m_state->desktopTex)
    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = m_captureWidth; td.Height = m_captureHeight;
        td.MipLevels = 1; td.ArraySize = 1;
        td.Format = hdrOutput ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        // RENDER_TARGET: the HDR conversion pass writes the SDR frame here.
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        HRESULT thr = m_state->d3dDevice->CreateTexture2D(&td, nullptr, &m_state->desktopTex);
        if (FAILED(thr) || !m_state->desktopTex)
        { std::cerr << "[" << LOG_TAG << "] CreateTexture2D(desktop) failed: 0x" << std::hex << thr << std::dec << "\n"; return false; }
    }
    if (!m_state->sharedTex)
    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = m_captureWidth; td.Height = m_captureHeight;
        td.MipLevels = 1; td.ArraySize = 1;
        td.Format = hdrOutput ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        // The pointer is drawn by the GPU; GDI interop is only for opt-in GDI capture.
        td.MiscFlags = m_state->useGdiCapture ? D3D11_RESOURCE_MISC_GDI_COMPATIBLE : 0;
        HRESULT thr = m_state->d3dDevice->CreateTexture2D(&td, nullptr, &m_state->sharedTex);
        if (FAILED(thr) || !m_state->sharedTex)
        { std::cerr << "[" << LOG_TAG << "] CreateTexture2D(shared) failed: 0x" << std::hex << thr << std::dec << "\n"; return false; }
    }

    if (m_state->gpu.Init(m_state->d3dDevice) &&
        m_state->gpu.BindTargets(m_state->d3dDevice, m_state->desktopTex, m_state->sharedTex, hdrOutput))
    {
        if (verbose)
            std::cerr << "[" << LOG_TAG << "] GPU post-processing ready (" << (hdrOutput ? "HDR10 10-bit output" : "SDR output")
                      << ", GPU pointer)\n";
    }
    else if (verbose)
    {
        std::cerr << "[" << LOG_TAG << "] GPU post-processing unavailable: HDR frames and the pointer "
                     "cannot be composited\n";
    }

    return true;
}

// ============================================================================
// SetupCudaCapture — register the shared texture with CUDA + linear NVENC buffer.
// (Unchanged from the proven CUDA-interop tail — encoder side already verified.)
//
// Safe to call again after a partial failure: each resource is created only when
// missing, and a failed call leaves its handle null. A size change always goes
// through DestroySession first (RecreateSession), which frees all of them.
// ============================================================================
bool NvFBCCapture::SetupCudaCapture()
{
    if (!m_state) return false;

    // In GDI-capture mode, CreateCaptureSession is skipped so sharedTex may not
    // exist yet. Create it here so CUDA registration can proceed.
    if (!m_state->sharedTex && m_state->d3dDevice && !m_hdrOutput)
    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = m_captureWidth; td.Height = m_captureHeight;
        td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        td.MiscFlags = D3D11_RESOURCE_MISC_GDI_COMPATIBLE;
        HRESULT thr = m_state->d3dDevice->CreateTexture2D(&td, nullptr, &m_state->sharedTex);
        if (FAILED(thr) || !m_state->sharedTex)
        { std::cerr << "[" << LOG_TAG << "] SetupCudaCapture: CreateTexture2D(shared) failed: 0x" << std::hex << thr << std::dec << "\n"; return false; }
        std::cerr << "[" << LOG_TAG << "] SetupCudaCapture: created sharedTex (" << m_captureWidth << "x" << m_captureHeight << ") for GDI-path\n";
    }

    if (!m_state->sharedTex) return false;

    CUresult cr = CUDA_SUCCESS;
    if (!m_state->resourceRegistered)
    {
        cr = cuGraphicsD3D11RegisterResource(&m_state->cudaResource, m_state->sharedTex,
                                             CU_GRAPHICS_REGISTER_FLAGS_NONE);
        if (cr != CUDA_SUCCESS)
        {
            std::cerr << "[" << LOG_TAG << "] cuGraphicsD3D11RegisterResource: " << CuErr(cr) << "\n";
            m_state->cudaResource = nullptr;
            return false;
        }
        m_state->resourceRegistered = true;
    }

    cr = cuGraphicsResourceSetMapFlags(m_state->cudaResource, CU_GRAPHICS_MAP_RESOURCE_FLAGS_READ_ONLY);
    if (cr != CUDA_SUCCESS) { std::cerr << "[" << LOG_TAG << "] cuGraphicsResourceSetMapFlags: " << CuErr(cr) << "\n"; return false; }

    m_state->linearPitch = static_cast<size_t>(m_captureWidth) * 4;
    m_state->linearSize  = m_state->linearPitch * m_captureHeight;
    if (!m_state->linearBuffer)
    {
        cr = cuMemAlloc(&m_state->linearBuffer, m_state->linearSize);
        if (cr != CUDA_SUCCESS)
        {
            std::cerr << "[" << LOG_TAG << "] cuMemAlloc(" << m_state->linearSize << "): " << CuErr(cr) << "\n";
            m_state->linearBuffer = 0;
            return false;
        }
    }

    m_state->registeredW = m_captureWidth;
    m_state->registeredH = m_captureHeight;
    std::cerr << "[" << LOG_TAG << "] CUDA interop ready (linear BGRA " << (m_state->linearSize / 1024) << " KB)\n";
    return true;
}

// ============================================================================
// GrabFrame — Sunshine duplication_t::next_frame() + steady-FPS re-emit.
//
//   release_frame() then AcquireNextFrame(timeoutMs):
//     S_OK              -> copy new desktop texture into sharedTex
//     WAIT_TIMEOUT      -> keep last surface (static desktop -> steady FPS)
//     ACCESS_LOST/etc.  -> recreate duplication, drop this tick
//   Then the unchanged CUDA map/copy hands NVENC a fresh linear buffer every
//   tick (fresh or duplicated frame), with a strictly-increasing monotonic pts.
// ============================================================================
bool NvFBCCapture::GrabFrame(FrameInfo& info)
{
    if (!m_initialized.load() || !m_state) return false;

    m_state->grabCalls++;

    // A live frame-rate switch changed the period: the old deadline and the
    // smoothed post-acquire cost were measured against the previous rate.
    if (m_pacingResetPending)
    {
        m_pacingResetPending = false;
        m_state->nextFrameDeadline = {};
        m_state->postAcquireWork = std::chrono::nanoseconds(0);
        std::cerr << "[" << LOG_TAG << "] Capture pacing retargeted to " << m_targetFPS << " fps\n";
    }

    using clock = std::chrono::steady_clock;
    const uint32_t fps = m_targetFPS ? m_targetFPS : 60;
    const UINT framePeriodMs = static_cast<UINT>(1000 / fps); // ~16-17ms at 60fps
    const auto framePeriodNs =
        std::chrono::nanoseconds(1000000000LL / static_cast<long long>(fps));

    // Desktop Duplication waits up to TimeoutInMilliseconds for a new frame
    // (Microsoft IDXGIOutputDuplication::AcquireNextFrame). On a static
    // desktop that wait consumes the whole value. The prior code measured
    // from the END of the previous iteration, so its elapsed value was almost
    // zero and it always waited a full 16 ms, then did ~5 ms of D3D/CUDA work:
    // a mechanical 48 fps ceiling. NVIDIA's DXGI sample computes its wait from
    // the frame start; we use the stricter absolute-deadline form and reserve
    // the measured post-acquire work as well.
    const auto frameStart = clock::now();
    UINT timeoutMs = framePeriodMs;
    if (m_state->nextFrameDeadline.time_since_epoch().count() != 0)
    {
        const auto remainingBudget =
            (m_state->nextFrameDeadline - frameStart) - m_state->postAcquireWork;
        const auto budgetMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(remainingBudget).count();
        timeoutMs = budgetMs > 0
            ? static_cast<UINT>((std::min)(budgetMs, static_cast<long long>(framePeriodMs)))
            : 0;
    }
    // GDI mode has no AcquireNextFrame call. Initializing this at frameStart
    // makes its measured post-acquire work exclude the final pacing sleep.
    auto acquireCompleted = frameStart;

    // Whole-operation lock: serializes against DestroySession() (CUDA teardown +
    // dup recreation), which takes the same mutex. The blocking AcquireNextFrame
    // is bounded to one frame period (timeoutMs), so teardown waits at most that.
    std::unique_lock<std::mutex> lk(m_state->mtx);

    // ── GDI-primary capture path (VDD on non-NVIDIA / IddCx adapter) ────────────
    // When the capture target is on a non-NVIDIA adapter (the VDD case), DDA is
    // useless (NVIDIA device can't see cross-adapter outputs). Use GDI BitBlt
    // directly — verified at 60fps on the live server. This bypasses AcquireNextFrame
    // entirely: CompositeDesktopGDI writes into sharedTex (GDI-compatible NVIDIA
    // texture), then the unchanged CUDA interop tail maps it to the linear buffer.
    if (m_state->useGdiCapture)
    {
        // Ensure sharedTex exists (created in CreateCaptureSession or SetupCudaCapture).
        if (!m_state->sharedTex)
        {
            // Create the shared texture on-demand if CreateCaptureSession was skipped.
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = m_captureWidth; td.Height = m_captureHeight;
            td.MipLevels = 1; td.ArraySize = 1;
            td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
            td.MiscFlags = D3D11_RESOURCE_MISC_GDI_COMPATIBLE;
            HRESULT thr = m_state->d3dDevice->CreateTexture2D(&td, nullptr, &m_state->sharedTex);
            if (FAILED(thr) || !m_state->sharedTex)
            { std::cerr << "[" << LOG_TAG << "] GDI-path: CreateTexture2D(shared) failed: 0x" << std::hex << thr << std::dec << "\n"; return false; }
        }

        // GDI BitBlt the live primary desktop into our CUDA-registered sharedTex.
        // CompositeDesktopGDI also draws the cursor (includes syncThreadDesktop).
        if (!CompositeDesktopGDI(m_state->sharedTex, m_state->outOriginX, m_state->outOriginY,
                                 m_captureWidth, m_captureHeight))
        {
            // GDI capture failed (very rare — only if desktop DC is unavailable).
            if (m_state->grabCalls <= 5 || (m_state->grabCalls % 120) == 0)
                std::cerr << "[" << LOG_TAG << "] GDI-path: CompositeDesktopGDI failed (grab #" << m_state->grabCalls << ")\n";
            lk.unlock();
            return false;
        }
        if (m_state->d3dContext) m_state->d3dContext->Flush();
        m_state->haveAnyFrame = true;

        if (m_state->grabCalls == 1)
            std::cerr << "[" << LOG_TAG << "] GDI-path: first frame captured — VDD capture is live\n";

        // Fall through to the CUDA interop tail below (same as DDA path).
        goto cuda_interop;
    }

    {   // DDA capture path (scoped so goto cuda_interop above is C++-legal).
    // While the duplication is being rebuilt (a refresh or resolution switch is a
    // modeset), the last desktop is re-sent on the normal cadence instead of
    // stalling the stream: a stall reads as 0 fps and a freeze in the browser.
    bool reemitOnly = false;
    if (!m_state->dup || !m_state->desktopTex || !m_state->sharedTex)
    {
        // Duplication was destroyed (ACCESS_LOST/reinit failed) or a failed
        // RecreateSession left it without textures. Per Microsoft
        // docs + Sunshine: re-sync the thread desktop, then try to recreate.
        // This makes capture self-heal after RDP session disconnect / admin
        // login / display topology changes. At most one attempt per 50 ms.
        bool healed = false;
        if (clock::now() >= m_state->nextDupAttempt)
        {
            SyncThreadDesktop();
            healed = CreateCaptureSession();
            m_state->nextDupAttempt = clock::now() + std::chrono::milliseconds(50);
            if (healed && m_state->dupAttempts <= 5)
                std::cerr << "[" << LOG_TAG << "] duplication self-healed on retry\n";
        }
        if (!healed && m_state->deviceLost)
        {
            lk.unlock();   // RecreateSession takes this lock itself
            if (clock::now() >= m_state->nextDeviceReopen)
            {
                RecreateSession();
                m_state->nextDeviceReopen = clock::now() + std::chrono::seconds(1);
            }
            else
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            return false;
        }
        if (!healed)
        {
            if (!m_state->haveAnyFrame)
            {
                // Nothing to re-send yet; retry on a later tick without spinning.
                lk.unlock();
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                return false;
            }
            reemitOnly = true;
        }
    }

    // --- Sunshine duplication_t::release_frame() : release the previous frame ---
    if (!reemitOnly && m_state->hasFrame)
    {
        // Microsoft requires ReleaseFrame before the next AcquireNextFrame.
        // Do not clear our ownership state until the call has completed:
        // ignoring a failed release makes the next acquire return
        // DXGI_ERROR_INVALID_CALL, then the old code destroyed/recreated the
        // duplication object while a game was presenting.
        const HRESULT releaseStatus = m_state->dup->ReleaseFrame();
        if (FAILED(releaseStatus) && releaseStatus != DXGI_ERROR_INVALID_CALL)
        {
            // ACCESS_LOST, or an error this duplication will not recover from:
            // keeping it would retry the same failing release forever.
            const uint32_t n = m_state->releaseFailureCount.fetch_add(1) + 1;
            if (n <= 5 || (n % 120) == 0)
                std::cerr << "[" << LOG_TAG << "] ReleaseFrame failed: 0x" << std::hex << releaseStatus
                          << std::dec << " — recreating duplication on next tick\n";
            m_state->hasFrame = false;
            m_state->dup->Release();
            m_state->dup = nullptr;
            reemitOnly = m_state->haveAnyFrame;
            if (!reemitOnly)
            {
                lk.unlock();
                return false;
            }
        }
        // INVALID_CALL here means the previous frame had already been
        // released. There is no outstanding frame to retain; the next acquire
        // is safe and should not trigger a topology rebuild.
        m_state->hasFrame = false;
    }

    // --- Sunshine duplication_t::next_frame() : AcquireNextFrame ----------------
    DXGI_OUTDUPL_FRAME_INFO frameInfo = {};
    IDXGIResource* deskRes = nullptr;
    // reemitOnly takes the static-desktop (WAIT_TIMEOUT) path: last desktop + pointer.
    HRESULT ar = reemitOnly ? DXGI_ERROR_WAIT_TIMEOUT
                            : m_state->dup->AcquireNextFrame(timeoutMs, &frameInfo, &deskRes);
    acquireCompleted = clock::now();

    bool gotNew = false;
    if (SUCCEEDED(ar))
    {
        m_state->hasFrame = true;
        m_state->dupAttempts = 0;
        const uint32_t n = m_state->acquiredCount.fetch_add(1);
        if (frameInfo.LastPresentTime.QuadPart != 0)
            m_state->presentedCount.fetch_add(1);
        else if (frameInfo.AccumulatedFrames != 0)
            m_state->accumulatedOnlyCount.fetch_add(1);
        else
            m_state->pointerOnlyCount.fetch_add(1);
        if (n == 0)
            std::cerr << "[" << LOG_TAG << "] First AcquireNextFrame S_OK — DXGI duplication is live\n";
        if (frameInfo.ProtectedContentMaskedOut)
        {
            const uint32_t masked = m_state->protectedContentCount.fetch_add(1) + 1;
            if (masked == 1 || (masked % 120) == 0)
            {
                std::cerr << "[" << LOG_TAG << "] Desktop Duplication reports "
                          << "ProtectedContentMaskedOut; Windows may have already "
                          << "blacked out protected content (no alternate capture "
                          << "path will be attempted)\n";
            }
        }

        // Pointer position/shape ride on the frame and must be read while it
        // is held (Microsoft Desktop Duplication "Updating the desktop pointer").
        m_state->gpu.UpdatePointer(m_state->d3dDevice, m_state->dup, frameInfo);

        // Sunshine duplication_t 1:1 (display_base.cpp next_frame + snapshot):
        // on S_OK the acquired IDXGIResource ALWAYS holds the current desktop
        // image, so we copy it on EVERY S_OK. We must NOT gate the copy on
        // frame_info.LastPresentTime. On the NVIDIA vGPU virtual-display head the
        // DDA returns S_OK with a fresh desktop image while reporting
        // LastPresentTime==0; gating on it froze desktopTex at the first frame,
        // so NVENC re-encoded one identical surface forever (constant 52084-byte
        // frames = a static image at full fps). Sunshine consults present-time
        // only for pacing, never to decide whether the surface has valid pixels.
        // (Microsoft DXGI DDA: AcquireNextFrame's returned surface is the current
        //  desktop on S_OK regardless of LastPresentTime.)
        if (deskRes && m_state->desktopTex && m_state->d3dContext)
        {
            ID3D11Texture2D* deskTex = nullptr;
            if (SUCCEEDED(deskRes->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&deskTex))) && deskTex)
            {
                // Desktop texture (desktopW x desktopH) -> encode-size desktopTex
                // (clean, no cursor): a plain copy when format and size match,
                // otherwise a shader pass that converts and scales.
                D3D11_TEXTURE2D_DESC dstDesc = {}; m_state->desktopTex->GetDesc(&dstDesc);
                D3D11_TEXTURE2D_DESC srcDesc = {}; deskTex->GetDesc(&srcDesc);
                const bool hdrFrame = (srcDesc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT);
                if (srcDesc.Format != m_state->lastFrameFormat)
                {
                    m_state->lastFrameFormat = srcDesc.Format;
                    if (hdrFrame && m_state->sdrWhiteNits <= 0.0f)
                        m_state->sdrWhiteNits = QuerySdrWhiteNits(m_state->outputDeviceName);
                    if (++m_state->frameFormatChanges <= 8)
                        std::cerr << "[" << LOG_TAG << "] DDA frames arrive as format "
                                  << static_cast<int>(srcDesc.Format)
                                  << (hdrFrame ? " (scRGB FP16): GPU conversion active"
                                               : (IsBgra8CaptureFormat(srcDesc.Format) ? " (BGRA8): GPU copy active"
                                                                                        : " (unsupported)"))
                                  << "\n";
                }

                bool copied = false;
                const bool sameSize = (srcDesc.Width == dstDesc.Width && srcDesc.Height == dstDesc.Height);
                if (IsBgra8CaptureFormat(srcDesc.Format) && sameSize && !m_state->gpu.hdrOutput)
                {
                    m_state->gpu.SetFit(srcDesc.Width, srcDesc.Height, dstDesc.Width, dstDesc.Height);
                    m_state->d3dContext->CopySubresourceRegion(m_state->desktopTex, 0, 0, 0, 0, deskTex, 0, nullptr);
                    copied = true;
                }
                else if (hdrFrame || IsBgra8CaptureFormat(srcDesc.Format))
                {
                    copied = m_state->gpu.DrawFrame(m_state->d3dDevice, m_state->d3dContext, deskTex, srcDesc,
                                                    dstDesc.Width, dstDesc.Height, m_state->sdrWhiteNits);
                    if (copied && !sameSize && (srcDesc.Width != m_state->scaledFromW || srcDesc.Height != m_state->scaledFromH))
                        std::cerr << "[" << LOG_TAG << "] desktop is " << srcDesc.Width << "x" << srcDesc.Height
                                  << "; scaling it to the " << dstDesc.Width << "x" << dstDesc.Height << " stream\n";
                }
                m_state->scaledFromW = sameSize ? 0 : srcDesc.Width;
                m_state->scaledFromH = sameSize ? 0 : srcDesc.Height;
                deskTex->Release();

                if (copied)
                {
                    gotNew = true;
                    m_state->lastFrameTimeUs = static_cast<uint64_t>(
                        std::chrono::duration_cast<std::chrono::microseconds>(
                            clock::now().time_since_epoch()).count());
                    if (!m_state->haveAnyFrame)
                        std::cerr << "[" << LOG_TAG << "] FIRST frame copied to desktopTex ("
                                  << srcDesc.Width << "x" << srcDesc.Height << ") — capture is live\n";
                    m_state->haveAnyFrame = true;
                }
            }
        }
        SafeRelease(deskRes);
    }
    else if (ar == DXGI_ERROR_WAIT_TIMEOUT)
    {
        // Static desktop: no new frame within the timeout. Re-emit the last
        // captured surface (Sunshine capture_e::timeout) for steady target FPS.
        m_state->timeoutCount.fetch_add(1);
        if (!reemitOnly) m_state->dupAttempts = 0;
        SafeRelease(deskRes);
    }
    else if (ar == DXGI_ERROR_INVALID_CALL)
    {
        // Per IDXGIOutputDuplication::AcquireNextFrame, INVALID_CALL means the
        // caller has not released the previous frame. It is not ACCESS_LOST,
        // and recreating the duplication interface introduces a visible capture
        // gap whenever a game is presenting. Attempt the required release and
        // retry the acquire next tick; only ACCESS_LOST below warrants rebuild.
        SafeRelease(deskRes);
        const HRESULT releaseStatus = m_state->dup->ReleaseFrame();
        if (SUCCEEDED(releaseStatus) || releaseStatus == DXGI_ERROR_INVALID_CALL)
        {
            m_state->hasFrame = false;
            std::cerr << "[" << LOG_TAG << "] AcquireNextFrame INVALID_CALL — "
                      << "released outstanding frame and will retry\n";
        }
        else if (releaseStatus == DXGI_ERROR_ACCESS_LOST)
        {
            m_state->hasFrame = false;
            m_state->dup->Release();
            m_state->dup = nullptr;
            std::cerr << "[" << LOG_TAG << "] AcquireNextFrame INVALID_CALL "
                      << "followed by ReleaseFrame ACCESS_LOST — recreating next tick\n";
        }
        else
        {
            const uint32_t n = m_state->releaseFailureCount.fetch_add(1) + 1;
            if (n <= 5 || (n % 120) == 0)
            {
                std::cerr << "[" << LOG_TAG << "] AcquireNextFrame INVALID_CALL; "
                          << "ReleaseFrame failed: 0x" << std::hex << releaseStatus
                          << std::dec << "\n";
            }
            // AcquireNextFrame proves a frame is still outstanding. Preserve
            // that ownership state so the next iteration retries ReleaseFrame
            // instead of issuing another invalid acquire.
            m_state->hasFrame = true;
        }
        lk.unlock();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        return false;
    }
    else if (ar == DXGI_ERROR_ACCESS_LOST || ar == DXGI_ERROR_ACCESS_DENIED || ar == WAIT_ABANDONED)
    {
        // Modeset / RDP attach / topology change / display reconfiguration —
        // recreate the duplication. Sunshine (display_base.cpp next_frame)
        // returns capture_e::reinit for all three codes: ACCESS_DENIED is the
        // secure (UAC / Winlogon) desktop, which only a duplication created
        // after SyncThreadDesktop can capture. INVALID_CALL is deliberately
        // handled above: Microsoft's contract defines it as a missing
        // ReleaseFrame, not a display topology change.
        SafeRelease(deskRes);
        if (m_state->dupAttempts < 5)
            std::cerr << "[" << LOG_TAG << "] AcquireNextFrame ACCESS_LOST (0x" << std::hex << ar << std::dec
                      << ") — recreating duplication\n";
        if (m_state->dup) { m_state->dup->Release(); m_state->dup = nullptr; }
        m_state->hasFrame = false;
        // Re-run DuplicateOutput on this same output (keeps sharedTex + CUDA).
        // Per Microsoft docs (IDXGIOutput1::DuplicateOutput): "If DuplicateOutput
        // fails … wait for system notification of desktop switches and then call
        // DuplicateOutput again." Sunshine retries indefinitely per frame tick.
        // We re-sync the thread desktop (handles session disconnect / RDP switch)
        // then retry. If it still fails (0x887a0025 = SESSION_DISCONNECTED), the
        // next GrabFrame tick will detect m_state->dup==nullptr and retry again.
        // Inside the 50 ms retry window (a rebuild that was lost again at once)
        // the rebuild is left to that path, so this cannot recreate every tick.
        if (clock::now() >= m_state->nextDupAttempt)
        {
            SyncThreadDesktop();
            if (CreateCaptureSession())
                m_sessionRecreations.fetch_add(1);
            m_state->nextDupAttempt = clock::now() + std::chrono::milliseconds(50);
        }
        // Fall through: this tick re-sends the last desktop (gotNew stays false),
        // so a modeset never stops the stream.
    }
    else
    {
        SafeRelease(deskRes);
        static std::atomic<uint32_t> s_otherErrors{0};
        const uint32_t n = s_otherErrors.fetch_add(1) + 1;
        if (n <= 5 || (n % 200) == 0)
            std::cerr << "[" << LOG_TAG << "] AcquireNextFrame error 0x" << std::hex << ar << std::dec
                      << " (x" << n << ") — recreating duplication on next tick\n";
        // Keeping this duplication would fail the same way on every tick. Drop it
        // and fall through: this tick re-sends the last desktop.
        SafeRelease(m_state->dup);
        m_state->hasFrame = false;
    }

    // --- COMPOSITE — on the GPU only ───────────────────────────────────────────
    // desktopTex (clean desktop) -> sharedTex, then the DDA pointer is blended
    // on top by the GPU. A static desktop (WAIT_TIMEOUT) re-emits the last
    // desktop with the current pointer, so movement still reaches the stream.
    if (m_state->sharedTex && m_state->d3dContext && (gotNew || m_state->haveAnyFrame))
    {
        m_state->gpu.Compose(m_state->d3dContext, m_state->desktopTex, m_state->sharedTex);
        m_state->d3dContext->Flush();
        if (gotNew)
        {
            m_state->haveAnyFrame = true;
            m_state->compositedOnce = true;
        }
    }

    // Nothing captured yet at all — nothing to encode.
    if (!m_state->haveAnyFrame)
    {
        if (m_state->grabCalls <= 5 || (m_state->grabCalls % 120) == 0)
            std::cerr << "[" << LOG_TAG << "] GrabFrame: no desktop frame yet (S_OK="
                      << m_state->acquiredCount.load() << " timeout=" << m_state->timeoutCount.load()
                      << " grabCalls=" << m_state->grabCalls << ")\n";
        lk.unlock();
        return false;
    }

    // When Windows composes fewer frames than the target (static desktop, or
    // the vGPU frame rate limiter), the gap is filled by re-sending the last
    // frame, so encoder fps alone cannot show the real desktop update rate.
    {
        const auto now = clock::now();
        ++m_state->rateWindowFrames;
        if (m_state->rateWindowStart == clock::time_point{})
        {
            m_state->rateWindowStart = now;
            m_state->rateWindowUpdatesBase = m_state->acquiredCount.load();
            m_state->rateWindowFrames = 0;
        }
        else if (now - m_state->rateWindowStart >= std::chrono::seconds(10))
        {
            const double secs = std::chrono::duration<double>(now - m_state->rateWindowStart).count();
            const uint32_t updates = m_state->acquiredCount.load() - m_state->rateWindowUpdatesBase;
            std::cerr << "[" << LOG_TAG << "] capture rate: " << static_cast<int>(updates / secs + 0.5)
                      << " desktop updates/s, " << static_cast<int>(m_state->rateWindowFrames / secs + 0.5)
                      << " frames/s captured (target " << fps << "), "
                      << m_state->frameFormatChanges << " frame-format switches since duplication start"
                      << "; S_OK totals presented=" << m_state->presentedCount.load()
                      << " accumulated-only=" << m_state->accumulatedOnlyCount.load()
                      << " pointer-only=" << m_state->pointerOnlyCount.load() << "\n";
            m_state->rateWindowStart = now;
            m_state->rateWindowUpdatesBase = m_state->acquiredCount.load();
            m_state->rateWindowFrames = 0;
        }
    }
    }   // end DDA capture path scope — goto cuda_interop (GDI path) jumps over this
        // entire block to the function-scope label below (skips no in-scope inits).

    // --- CUDA interop: map sharedTex -> array -> linear (on-GPU) ----------------
cuda_interop:
    // A failed copy returns before the pacing sleep below, so back off here.
    const auto cudaFailed = [&](const char* what, CUresult code) {
        const uint32_t n = ++m_state->cudaFailures;
        if (n <= 5 || (n % 200) == 0)
            std::cerr << "[" << LOG_TAG << "] " << what << ": " << CuErr(code) << " (x" << n << ")\n";
        lk.unlock();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        return false;
    };

    // Re-check registration under the lock (DestroySession clears these). After a
    // failed RecreateSession only the duplication heals above, so finish the CUDA
    // half here, at most twice a second.
    if (!m_state->resourceRegistered || !m_state->cudaResource || !m_state->linearBuffer)
    {
        bool ready = false;
        if (clock::now() >= m_state->nextCudaSetup)
        {
            ready = SetupCudaCapture();
            m_state->nextCudaSetup = clock::now() + std::chrono::milliseconds(500);
        }
        if (!ready)
        {
            lk.unlock();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            return false;
        }
    }

    CUresult cr = cuGraphicsMapResources(1, &m_state->cudaResource, 0);
    if (cr != CUDA_SUCCESS) return cudaFailed("cuGraphicsMapResources", cr);

    CUarray mapped = nullptr;
    cr = cuGraphicsSubResourceGetMappedArray(&mapped, m_state->cudaResource, 0, 0);
    if (cr != CUDA_SUCCESS || !mapped)
    {
        cuGraphicsUnmapResources(1, &m_state->cudaResource, 0);
        return cudaFailed("cuGraphicsSubResourceGetMappedArray", cr);
    }

    CUDA_MEMCPY2D cpy = {};
    cpy.srcMemoryType = CU_MEMORYTYPE_ARRAY;  cpy.srcArray = mapped;
    cpy.dstMemoryType = CU_MEMORYTYPE_DEVICE; cpy.dstDevice = m_state->linearBuffer;
    cpy.dstPitch     = m_state->linearPitch;
    cpy.WidthInBytes = static_cast<size_t>(m_captureWidth) * 4;
    cpy.Height       = m_captureHeight;
    cr = cuMemcpy2D(&cpy);
    cuGraphicsUnmapResources(1, &m_state->cudaResource, 0);
    if (cr != CUDA_SUCCESS) return cudaFailed("cuMemcpy2D", cr);
    m_state->cudaFailures = 0;

    // ── Monotonic presentation timestamp (CRITICAL for live WebRTC) ─────────
    // Must advance every tick (NvFBC dwTimeoutMs model: a duplicated frame still
    // advances the presentation clock). Derived from a steady monotonic clock so
    // the pts strictly increases at the target cadence even on a static desktop —
    // exactly what the RTP timeline / browser jitter buffer needs for live play.
    auto now = clock::now();
    if (m_state->captureClockStart.time_since_epoch().count() == 0)
        m_state->captureClockStart = now - std::chrono::milliseconds(framePeriodMs);

    info.cudaPtr      = m_state->linearBuffer;
    info.width        = m_captureWidth;
    info.height       = m_captureHeight;
    info.pitch        = static_cast<uint32_t>(m_state->linearPitch);
    info.byteSize     = static_cast<uint32_t>(m_state->linearSize);
    info.timestampUs  = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(now - m_state->captureClockStart).count());
    info.frameNumber  = ++m_state->frameNumber;
    // Every paced tick delivers a valid linear buffer (fresh or re-emitted), so
    // every tick is encodable — NVENC/WebRTC must run at a steady target FPS.
    info.isNewFrame   = true;
    info.missedFrames = 0;
    m_frameCounter.fetch_add(1);

    lk.unlock();

    // ── High-precision deadline pacing ────────────────────────────────────
    // Use the high-resolution waitable timer for the fractional remainder that
    // AcquireNextFrame's millisecond timeout cannot express. Feed the measured
    // post-acquire cost into the NEXT iteration's acquire budget, never the
    // current one, so the GDI path and DDA path share the same pacing model.
    {
        const auto workCompleted = clock::now();
        const auto measuredWork = std::chrono::duration_cast<std::chrono::nanoseconds>(
            workCompleted - acquireCompleted);
        // A short EWMA prevents one unusual frame from collapsing the next
        // acquire window. Cap at half a period so there is always time to
        // observe a real desktop update instead of spinning at timeout 0.
        const auto blended = (m_state->postAcquireWork * 3 + measuredWork) / 4;
        m_state->postAcquireWork = (std::min)(blended, framePeriodNs / 2);

        const auto nowp = workCompleted;
        if (m_state->nextFrameDeadline.time_since_epoch().count() == 0)
            m_state->nextFrameDeadline = nowp + framePeriodNs;
        const auto remaining = m_state->nextFrameDeadline - nowp;
        // Only sleep for a sane sub-2-period remainder (guards against clock jumps).
        if (remaining > std::chrono::nanoseconds(0) && remaining <= framePeriodNs * 2)
            PreciseSleepFor(m_state->paceTimer, remaining);
        // Advance the anchor. If we fell >1 period behind (heavy frame / stall),
        // resync to now+period so we don't emit a catch-up burst.
        m_state->nextFrameDeadline += framePeriodNs;
        const auto after = clock::now();
        if (m_state->nextFrameDeadline < after - framePeriodNs)
            m_state->nextFrameDeadline = after + framePeriodNs;
    }

    m_state->lastFrameEndTime = clock::now();
    // The frame leaves at the pacing deadline, so stamp it there. This becomes the
    // RTP timestamp; stamping at acquire (anywhere in the period, depending on when
    // DXGI returned) jittered it by up to a frame while the pointer moved, and
    // Chrome skips frames whose render time is more than 5 ms late.
    info.timestampUs = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
        m_state->lastFrameEndTime - m_state->captureClockStart).count());

    return true;
}

// ============================================================================
// RecreateSession — rebuild duplication + CUDA resources after a mode/size change.
// ============================================================================
bool NvFBCCapture::RecreateSession()
{
    m_sessionRecreations.fetch_add(1);
    std::cerr << "[" << LOG_TAG << "] Recreating DXGI duplication (#" << m_sessionRecreations.load() << ")\n";
    DestroySession();
    if (m_state->deviceLost)
    {
        // A GPU reset can also take the CUDA context and the encoder, which this
        // class does not own. The service starts a new server when this one exits.
        if (std::chrono::steady_clock::now() - m_state->deviceLostSince > kDeviceLostLimit)
        {
            std::cerr << "[" << LOG_TAG << "] graphics device not recovered; exiting so the service "
                         "restarts the server" << std::endl;
            TerminateProcess(GetCurrentProcess(), kDeviceLostExitCode);
        }
        SafeRelease(m_state->output);
        SafeRelease(m_state->d3dContext);
        SafeRelease(m_state->d3dDevice);
        m_state->useGdiCapture = false;
        SyncThreadDesktop();   // CreateNvFBCHandle changes the display topology
        if (!CreateNvidiaDevice(m_state->d3dDevice, m_state->d3dContext) || !CreateNvFBCHandle()) return false;
    }
    // GDI capture has no output to duplicate; SetupCudaCapture creates its texture.
    if (!m_state->useGdiCapture && !CreateCaptureSession()) return false;
    if (!SetupCudaCapture())     return false;
    if (m_state->deviceLost)
    {
        m_state->deviceLost = false;
        std::cerr << "[" << LOG_TAG << "] graphics device replaced after "
                  << std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::steady_clock::now() - m_state->deviceLostSince).count()
                  << " ms; capture continues\n";
    }
    return true;
}

// ============================================================================
// Lifecycle helpers
// ============================================================================
void NvFBCCapture::DestroySessionKeepHandle()
{
    if (!m_state) return;
    std::cerr << "[" << LOG_TAG << "] DestroySessionKeepHandle (captured " << m_frameCounter.load() << " frames)\n";
    DestroySession();
    m_initialized.store(false);
}

void NvFBCCapture::Terminate()
{
    if (!m_initialized.exchange(false) && !m_state) return;
    std::cerr << "[" << LOG_TAG << "] Terminating (captured " << m_frameCounter.load()
              << " frames, " << m_sessionRecreations.load() << " recreations)\n";
    DestroySession();
    DestroyHandle();
    m_state.reset();
}

// CUDA Driver API contract (docs.nvidia.com, 6.8 Context Management): a CUDA context
// is current PER CPU thread. cuCtxCreate associates the context with the INIT thread
// only, and ServerApp*::InitCUDA then FLOATS it (cuCtxPopCurrent) so no thread holds it.
// The capture thread (which runs SetupCudaCapture + GrabFrame's cuGraphics*/cuMemcpy2D)
// therefore has NO current context, and those driver calls fault inside nvcuda64.dll
// (0xC0000005). Bind the floating context to THIS (capture) thread — the same pattern
// every other CUDA consumer in the SDK uses (VideoEncodeEngine/NvEncoderCuda push/pop,
// ServerAppLinux pushes the ctx before nvFBCCreateHandle). The capture thread is
// dedicated, so a persistent cuCtxSetCurrent (vs per-call push/pop) is sufficient.
bool NvFBCCapture::BindContext()
{
    if (!m_contextReleased.load()) { std::cerr << "[" << LOG_TAG << "] BindContext lifecycle bug\n"; return false; }
    if (m_cudaCtx)
    {
        CUresult cr = cuCtxSetCurrent(m_cudaCtx);
        if (cr != CUDA_SUCCESS) { std::cerr << "[" << LOG_TAG << "] cuCtxSetCurrent(bind): " << CuErr(cr) << "\n"; return false; }
    }
    m_contextReleased.store(false);
    return true;
}
bool NvFBCCapture::ReleaseContext() { if (m_cudaCtx) cuCtxSetCurrent(nullptr); m_contextReleased.store(true); return true; }

void NvFBCCapture::DestroySession()
{
    if (!m_state) return;

    // Everything that GrabFrame touches (dup, sharedTex, CUDA resources) is freed
    // under the SAME mutex GrabFrame holds for its acquire + CUDA copy, so this
    // can never overlap an in-flight capture tick (fixes the nvcuda64.dll
    // 0xC0000005 use-after-free on client reconnect). GrabFrame re-checks dup /
    // resourceRegistered under the lock and safely drops the in-flight tick.
    std::lock_guard<std::mutex> lk(m_state->mtx);

    // CUDA frees below (cuGraphicsUnregisterResource / cuMemFree) require the context
    // to be current on the calling thread. DestroySession runs on the capture thread
    // (already bound via BindContext) but can also run from the destructor thread, so
    // bind defensively here too (idempotent on the capture thread).
    if (m_cudaCtx) cuCtxSetCurrent(m_cudaCtx);

    // Release any held duplication frame, then the duplication object itself.
    if (m_state->dup)
    {
        if (m_state->hasFrame) { m_state->dup->ReleaseFrame(); m_state->hasFrame = false; }
        m_state->dup->Release();
        m_state->dup = nullptr;
    }

    if (m_state->resourceRegistered && m_state->cudaResource)
    { cuGraphicsUnregisterResource(m_state->cudaResource); m_state->cudaResource = nullptr; m_state->resourceRegistered = false; }
    if (m_state->linearBuffer)
    { cuMemFree(m_state->linearBuffer); m_state->linearBuffer = 0; m_state->linearPitch = 0; m_state->linearSize = 0; }

    // Views onto desktopTex/sharedTex must go before the textures themselves.
    m_state->gpu.Release();
    SafeRelease(m_state->sharedTex);
    SafeRelease(m_state->desktopTex);

    m_state->haveAnyFrame = false;
    m_state->acquiredCount.store(0);
    m_state->presentedCount.store(0);
    m_state->accumulatedOnlyCount.store(0);
    m_state->pointerOnlyCount.store(0);
    m_state->timeoutCount.store(0);
    m_state->grabCalls = 0;
    m_state->compositedOnce = false;
    m_state->lastCursorX = INT_MIN; m_state->lastCursorY = INT_MIN;
    m_state->lastCursorVisible = false;
    m_state->nextFrameDeadline = {};   // reset pacing clock for next session
    m_state->lastFrameEndTime = {};    // reset NVIDIA Grab60FPS frame-end stamp
    // captureClockStart is kept: a live resolution switch runs through here, and
    // connected sessions rebase on this clock, so its pts must never restart.
}

void NvFBCCapture::DestroyHandle()
{
    if (!m_state) return;
    if (m_state->paceTimer) { CloseHandle(m_state->paceTimer); m_state->paceTimer = nullptr; }
    SafeRelease(m_state->output);
    SafeRelease(m_state->d3dContext);
    SafeRelease(m_state->d3dDevice);
    m_state->monitor = nullptr;
}

} // namespace nsdk::video

#endif // _WIN32

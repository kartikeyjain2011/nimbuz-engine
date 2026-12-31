/*
 * NimbusStream SDK — NvFBC CUDA Frame Capture Implementation
 *
 * AMD reference: sdk/video/DesktopCapture.cpp (AMFDisplayCapture)
 *   - Init: AMFContext::CreateComponent("AMFDisplayCapture")
 *   - Capture: component->QueryOutput → AMFSurface in GPU memory
 *   - Terminate: component->Terminate()
 *
 * NVIDIA equivalent: NvFBC CAPTURE_SHARED_CUDA
 *   - Load NvFBC64.dll (Windows) or libnvidia-fbc.so.1 (Linux) at runtime
 *   - NvFBCCreateInstance → function table
 *   - NvFBCCreateHandle → session handle
 *   - NvFBCCreateCaptureSession(CAPTURE_SHARED_CUDA) → capture session
 *   - NvFBCToCudaSetUp(NV12) → CUDA capture setup
 *   - NvFBCToCudaGrabFrame → CUdeviceptr to NV12 frame in VRAM
 *   - NvFBCDestroyCaptureSession + NvFBCDestroyHandle → cleanup
 *
 * NvFBC API reference: backend/nimbus-stream/include/NvFBC.h
 * Working reference: backend/nimbus-stream/src/nvfbc_cuda_capture.cpp
 * Steering guide: .kiro/steering/nvidia-sdk-reference.md
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "NvFBCCapture.h"

// ============================================================================
// Platform split for the single desktop-capture component (AMD parity:
// AMFDisplayCapture is one component with a per-platform backend).
//
//   Linux  : NvFBC (libnvidia-fbc.so.1) — implemented in THIS file below.
//   Windows: DXGI Desktop Duplication + CUDA-D3D11 interop — implemented in
//            NvFBCCaptureWin.cpp. NVIDIA deprecated NvFBC on Windows 10+
//            (developer.nvidia.com/capture-sdk) and recommends the native
//            Windows capture APIs; NVIDIA's own AppEncD3D11 sample uses the
//            DXGI Duplication -> D3D11 -> NVENC path.
//
// This entire file is therefore compiled ONLY on non-Windows targets. On
// Windows the build picks NvFBCCaptureWin.cpp instead, so the NvFBCCapture
// class has exactly one definition per platform (no duplicate symbols).
// ============================================================================
#ifndef _WIN32

#include <cstring>
#include <cstdio>
#include <iostream>

// Dynamic library loading — NvFBC is shipped by NVIDIA as a runtime library
// (no static link option), so it must be loaded at runtime on Linux via
// dlopen / dlsym / dlclose. Matches NvFBCCursorCapture.cpp / VideoEncodeEngine.cpp.
#include <dlfcn.h>

// ============================================================================
// Use the real NvFBC.h header for correct struct layouts and ABI compatibility.
//
// CRITICAL: Do NOT use local type definitions for NvFBC structs.
// The real NvFBC.h uses NVFBC_STRUCT_VERSION() which encodes sizeof(struct)
// into the version field. If struct sizes differ (e.g., due to missing fields),
// NvFBC will return NVFBC_ERR_INVALID_PARAM or silently corrupt memory.
//
// Verified issues with local definitions:
//   1. NVFBC_TOCUDA_GRAB_FLAGS_NOWAIT_IF_NEW_FRAME_READY = (1<<0) in local defs
//      but (1<<2) in real NvFBC.h — wrong flag causes blocking capture
//   2. NVFBC_GET_STATUS_PARAMS has additional fields in newer SDK versions
//      that change sizeof() and break NVFBC_STRUCT_VERSION encoding
//   3. NVFBC_CREATE_CAPTURE_SESSION_PARAMS has version-dependent fields
//
// The real NvFBC.h is at: backend/nimbus-stream/include/NvFBC.h
// ============================================================================
#include "NvFBC.h"

// Map the real NvFBC types to our _LOCAL names for minimal code changes
typedef NVFBCSTATUS NVFBCSTATUS_LOCAL;
typedef NVFBC_BOOL NVFBC_BOOL_LOCAL;
#define NVFBC_TRUE_LOCAL NVFBC_TRUE
#define NVFBC_FALSE_LOCAL NVFBC_FALSE
typedef NVFBC_CAPTURE_TYPE NVFBC_CAPTURE_TYPE_LOCAL;
#define NVFBC_CAPTURE_SHARED_CUDA_LOCAL NVFBC_CAPTURE_SHARED_CUDA
typedef NVFBC_BUFFER_FORMAT NVFBC_BUFFER_FORMAT_LOCAL;
#define NVFBC_BUFFER_FORMAT_NV12_LOCAL NVFBC_BUFFER_FORMAT_NV12
typedef NVFBC_TRACKING_TYPE NVFBC_TRACKING_TYPE_LOCAL;
#define NVFBC_TRACKING_DEFAULT_LOCAL NVFBC_TRACKING_DEFAULT
typedef NVFBC_BACKEND NVFBC_BACKEND_LOCAL;
#define NVFBC_BACKEND_AUTO_LOCAL NVFBC_BACKEND_AUTO
#define NVFBC_BACKEND_X11_LOCAL NVFBC_BACKEND_X11
#define NVFBC_BACKEND_PIPEWIRE_LOCAL NVFBC_BACKEND_PIPEWIRE
#define NVFBC_BACKEND_DIRECT_LOCAL NVFBC_BACKEND_DIRECT
// NVFBC_TOCUDA_GRAB_FLAGS: use real values from NvFBC.h
// Real value: NVFBC_TOCUDA_GRAB_FLAGS_NOWAIT_IF_NEW_FRAME_READY = (1 << 2)
// NOT (1 << 0) as incorrectly defined in previous local definitions
typedef uint32_t NVFBC_TOCUDA_GRAB_FLAGS_LOCAL;
#define NVFBC_TOCUDA_GRAB_FLAGS_NOWAIT_IF_NEW_FRAME_READY_LOCAL NVFBC_TOCUDA_GRAB_FLAGS_NOWAIT_IF_NEW_FRAME_READY
typedef NVFBC_SESSION_HANDLE NVFBC_SESSION_HANDLE_LOCAL;
typedef NVFBC_SIZE NVFBC_SIZE_LOCAL;
typedef NVFBC_FRAME_GRAB_INFO NVFBC_FRAME_GRAB_INFO_LOCAL;
typedef NVFBC_CREATE_HANDLE_PARAMS NVFBC_CREATE_HANDLE_PARAMS_LOCAL;
#define NVFBC_CREATE_HANDLE_PARAMS_VER_LOCAL NVFBC_CREATE_HANDLE_PARAMS_VER
typedef NVFBC_DESTROY_HANDLE_PARAMS NVFBC_DESTROY_HANDLE_PARAMS_LOCAL;
#define NVFBC_DESTROY_HANDLE_PARAMS_VER_LOCAL NVFBC_DESTROY_HANDLE_PARAMS_VER
typedef NVFBC_GET_STATUS_PARAMS NVFBC_GET_STATUS_PARAMS_LOCAL;
#define NVFBC_GET_STATUS_PARAMS_VER_LOCAL NVFBC_GET_STATUS_PARAMS_VER
typedef NVFBC_CREATE_CAPTURE_SESSION_PARAMS NVFBC_CREATE_CAPTURE_SESSION_PARAMS_LOCAL;
#define NVFBC_CREATE_CAPTURE_SESSION_PARAMS_VER_LOCAL NVFBC_CREATE_CAPTURE_SESSION_PARAMS_VER
typedef NVFBC_DESTROY_CAPTURE_SESSION_PARAMS NVFBC_DESTROY_CAPTURE_SESSION_PARAMS_LOCAL;
#define NVFBC_DESTROY_CAPTURE_SESSION_PARAMS_VER_LOCAL NVFBC_DESTROY_CAPTURE_SESSION_PARAMS_VER
typedef NVFBC_TOCUDA_SETUP_PARAMS NVFBC_TOCUDA_SETUP_PARAMS_LOCAL;
#define NVFBC_TOCUDA_SETUP_PARAMS_VER_LOCAL NVFBC_TOCUDA_SETUP_PARAMS_VER
typedef NVFBC_TOCUDA_GRAB_FRAME_PARAMS NVFBC_TOCUDA_GRAB_FRAME_PARAMS_LOCAL;
#define NVFBC_TOCUDA_GRAB_FRAME_PARAMS_VER_LOCAL NVFBC_TOCUDA_GRAB_FRAME_PARAMS_VER
typedef NVFBC_BIND_CONTEXT_PARAMS NVFBC_BIND_CONTEXT_PARAMS_LOCAL;
#define NVFBC_BIND_CONTEXT_PARAMS_VER_LOCAL NVFBC_BIND_CONTEXT_PARAMS_VER
typedef NVFBC_RELEASE_CONTEXT_PARAMS NVFBC_RELEASE_CONTEXT_PARAMS_LOCAL;
#define NVFBC_RELEASE_CONTEXT_PARAMS_VER_LOCAL NVFBC_RELEASE_CONTEXT_PARAMS_VER
typedef NVFBC_API_FUNCTION_LIST NVFBC_API_FUNCTION_LIST_LOCAL;
typedef NVFBCSTATUS (NVFBCAPI *PNVFBCCREATEINSTANCE_LOCAL)(NVFBC_API_FUNCTION_LIST_LOCAL*);

namespace
{
    static const char* LOG_TAG = "NvFBCCapture";

    static constexpr const char* NVFBC_LIB_NAME = "libnvidia-fbc.so.1";

    // ── Dynamic library helpers (Linux) ─────────────────────────────────────
    // NvFBC is loaded at runtime via dlopen/dlsym/dlclose (no static link).
    // Matches the pattern used by NvFBCCursorCapture.cpp / VideoEncodeEngine.cpp.
    // (Windows uses DXGI Desktop Duplication in NvFBCCaptureWin.cpp, not NvFBC.)
    static void* NvFBC_LoadLibrary(const char* name)
    {
        return ::dlopen(name, RTLD_NOW);
    }

    static void* NvFBC_GetSymbol(void* handle, const char* symbol)
    {
        return ::dlsym(handle, symbol);
    }

    static void NvFBC_FreeLibrary(void* handle)
    {
        ::dlclose(handle);
    }

    static const char* NvFBC_LibError()
    {
        const char* e = ::dlerror();
        return e ? e : "unknown";
    }

    static const char* NvFBCStatusStr(NVFBCSTATUS_LOCAL status)
    {
        switch (status)
        {
        case NVFBC_SUCCESS:           return "SUCCESS";
        case NVFBC_ERR_API_VERSION:   return "API_VERSION";
        case NVFBC_ERR_INTERNAL:      return "INTERNAL";
        case NVFBC_ERR_INVALID_PARAM: return "INVALID_PARAM";
        case NVFBC_ERR_INVALID_PTR:   return "INVALID_PTR";
        case NVFBC_ERR_INVALID_HANDLE:return "INVALID_HANDLE";
        case NVFBC_ERR_MAX_CLIENTS:   return "MAX_CLIENTS";
        case NVFBC_ERR_UNSUPPORTED:   return "UNSUPPORTED";
        case NVFBC_ERR_OUT_OF_MEMORY: return "OUT_OF_MEMORY";
        case NVFBC_ERR_BAD_REQUEST:   return "BAD_REQUEST";
        case NVFBC_ERR_X:             return "X_ERROR";
        case NVFBC_ERR_CUDA:          return "CUDA_ERROR";
        case NVFBC_ERR_MUST_RECREATE: return "MUST_RECREATE";
        default:                      return "UNKNOWN";
        }
    }
}

// ============================================================================
// NvFBCState — opaque internal state (keeps NvFBC types out of header)
// ============================================================================

namespace nsdk::video
{

struct NvFBCCapture::NvFBCState
{
    void*                           libHandle       = nullptr;
    NVFBC_API_FUNCTION_LIST_LOCAL   pFn             = {};
    NVFBC_SESSION_HANDLE_LOCAL      fbcHandle       = 0;
    bool                            handleCreated   = false;
    bool                            sessionCreated  = false;
    bool                            cudaSetupDone   = false;
};

// ============================================================================
// Constructor / Destructor
// ============================================================================

NvFBCCapture::NvFBCCapture(CUcontext cudaCtx)
    : m_cudaCtx(cudaCtx)
{
}

NvFBCCapture::~NvFBCCapture()
{
    Terminate();
}

// ============================================================================
// Init — full NvFBC initialization
//
// NvFBC API flow (from steering guide):
//   1. dlopen("libnvidia-fbc.so.1")
//   2. NvFBCCreateInstance → function table
//   3. NvFBCCreateHandle → session handle
//   4. NvFBCGetStatus → screen size, capabilities
//   5. NvFBCCreateCaptureSession(CAPTURE_SHARED_CUDA)
//   6. NvFBCToCudaSetUp(NV12)
// ============================================================================

bool NvFBCCapture::Init(uint32_t width, uint32_t height, uint32_t fps)
{
    if (m_initialized.load())
    {
        std::cerr << "[" << LOG_TAG << "] Already initialized\n";
        return false;
    }

    m_captureWidth = width;
    m_captureHeight = height;
    m_targetFPS = fps;

    std::cerr << "[" << LOG_TAG << "] Initializing NvFBC CUDA capture: "
              << width << "x" << height << " @ " << fps << " fps\n";

    if (!LoadNvFBCLibrary()) return false;
    if (!CreateNvFBCHandle()) return false;
    if (!CreateCaptureSession()) return false;
    if (!SetupCudaCapture()) return false;

    m_initialized.store(true);
    std::cerr << "[" << LOG_TAG << "] NvFBC CUDA capture initialized: "
              << m_captureWidth << "x" << m_captureHeight << "\n";
    return true;
}

// ============================================================================
// LoadAndCheckStatus — Phase 1 of two-phase init (main thread)
//
// Loads NvFBC library, creates handle, checks screen status.
// Releases NvFBC context so the capture thread can bind it.
//
// Per NvFBC.h: "If an application needs to use an FBC handle from a
// different thread, it must first unbind the context from the current
// thread using NvFBCReleaseContext, then bind it to the new thread
// using NvFBCBindContext."
//
// This two-phase pattern is required when the capture thread is different
// from the main thread (which is always the case in our architecture).
// ============================================================================

bool NvFBCCapture::LoadAndCheckStatus(uint32_t width, uint32_t height, uint32_t fps)
{
    if (m_initialized.load()) return false;

    m_captureWidth = width;
    m_captureHeight = height;
    m_targetFPS = fps;

    std::cerr << "[" << LOG_TAG << "] LoadAndCheckStatus: "
              << width << "x" << height << " @ " << fps << " fps\n";

    if (!LoadNvFBCLibrary()) return false;
    if (!CreateNvFBCHandle()) return false;

    // Release NvFBC context from main thread so capture thread can BindContext.
    ReleaseContext();

    std::cerr << "[" << LOG_TAG << "] NvFBC loaded, handle created, "
              << "context released for capture thread\n";
    return true;
}

// ============================================================================
// InitOnCaptureThread — Phase 2 of two-phase init (capture thread)
//
// Creates capture session and CUDA setup on the capture thread.
// MUST be called from the thread that will call GrabFrame().
// Per NvFBC.h: GLX context is bound to the creating thread.
// ============================================================================

bool NvFBCCapture::InitOnCaptureThread()
{
    if (m_initialized.load()) return true;
    if (!m_state || !m_state->handleCreated) return false;

    std::cerr << "[" << LOG_TAG << "] Creating capture session on capture thread\n";

    // Bind NvFBC context to this thread (was released on main thread)
    if (!BindContext())
    {
        std::cerr << "[" << LOG_TAG << "] BindContext failed on capture thread\n";
        return false;
    }
    std::cerr << "[" << LOG_TAG << "] Context bound to capture thread\n";

    if (!CreateCaptureSession()) return false;
    if (!SetupCudaCapture()) return false;

    m_initialized.store(true);
    std::cerr << "[" << LOG_TAG << "] Capture session created on capture thread: "
              << m_captureWidth << "x" << m_captureHeight << "\n";
    return true;
}

// ============================================================================
// DestroySessionKeepHandle — tear down capture session, keep handle alive
//
// AMD pattern: When all clients disconnect, the capture thread stops.
// The capture session is destroyed but the handle persists. When a new
// client connects, the capture thread restarts and InitOnCaptureThread()
// re-creates the session on the new thread.
//
// Per NvFBC.h: "The handle can be used to create a new capture session
// after the previous one has been destroyed."
//
// This is the proper lifecycle for cloud gaming reconnection:
//   1. All clients disconnect → capture thread stops
//   2. DestroySessionKeepHandle() — destroys session, resets m_initialized
//   3. ReleaseContext() — unbinds NvFBC context from old thread
//   4. New client connects → capture thread starts
//   5. InitOnCaptureThread() — binds context, creates new session
// ============================================================================

void NvFBCCapture::DestroySessionKeepHandle()
{
    if (!m_state || !m_state->handleCreated) return;

    std::cerr << "[" << LOG_TAG << "] DestroySessionKeepHandle (captured "
              << m_frameCounter.load() << " frames)\n";

    // Destroy the capture session (CUDA setup + capture session)
    // but keep the NvFBC handle and library loaded
    DestroySession();

    // Reset m_initialized so InitOnCaptureThread() will re-create
    // the session on the next capture thread
    m_initialized.store(false);

    std::cerr << "[" << LOG_TAG << "] Session destroyed, handle preserved for reconnect\n";
}

// ============================================================================
// Terminate — cleanup all NvFBC resources
// ============================================================================

void NvFBCCapture::Terminate()
{
    if (!m_initialized.exchange(false))
        return;

    std::cerr << "[" << LOG_TAG << "] Terminating (captured "
              << m_frameCounter.load() << " frames, "
              << m_sessionRecreations.load() << " session recreations)\n";

    DestroySession();
    DestroyHandle();

    if (m_state && m_state->libHandle)
    {
        NvFBC_FreeLibrary(m_state->libHandle);
        m_state->libHandle = nullptr;
    }

    m_state.reset();
}

// ============================================================================
// LoadNvFBCLibrary — dlopen libnvidia-fbc.so.1 + NvFBCCreateInstance
//
// NvFBC is shipped as a runtime library by NVIDIA — no static link option.
// dlopen is the only way to load it, matching NVIDIA's own samples.
// ============================================================================

bool NvFBCCapture::LoadNvFBCLibrary()
{
    m_state = std::make_unique<NvFBCState>();

    m_state->libHandle = NvFBC_LoadLibrary(NVFBC_LIB_NAME);
    if (!m_state->libHandle)
    {
        std::cerr << "[" << LOG_TAG << "] Failed to load " << NVFBC_LIB_NAME << ": "
                  << NvFBC_LibError() << "\n";
        std::cerr << "[" << LOG_TAG << "] NvFBC requires NVIDIA driver 570+ with "
                  << "datacenter/vGPU/Quadro GPU\n";
        return false;
    }

    auto createInstance = reinterpret_cast<PNVFBCCREATEINSTANCE_LOCAL>(
        NvFBC_GetSymbol(m_state->libHandle, "NvFBCCreateInstance"));
    if (!createInstance)
    {
        std::cerr << "[" << LOG_TAG << "] NvFBCCreateInstance not found: "
                  << NvFBC_LibError() << "\n";
        return false;
    }

    memset(&m_state->pFn, 0, sizeof(m_state->pFn));
    m_state->pFn.dwVersion = NVFBC_VERSION;  // From real NvFBC.h

    NVFBCSTATUS_LOCAL status = createInstance(&m_state->pFn);
    if (status != NVFBC_SUCCESS)
    {
        std::cerr << "[" << LOG_TAG << "] NvFBCCreateInstance failed: "
                  << NvFBCStatusStr(status) << "\n";
        return false;
    }

    std::cerr << "[" << LOG_TAG << "] NvFBC API v"
              << NVFBC_VERSION_MAJOR << "." << NVFBC_VERSION_MINOR
              << " loaded via dlopen\n";
    return true;
}

// ============================================================================
// CreateNvFBCHandle — create NvFBC session handle
//
// BACKEND_AUTO: NvFBC selects X11 if DISPLAY is set, PipeWire on Wayland,
// or Direct if neither. For our cloud gaming VMs, DISPLAY=:1 → X11 backend.
// ============================================================================

bool NvFBCCapture::CreateNvFBCHandle()
{
    NVFBC_CREATE_HANDLE_PARAMS_LOCAL handleParams;
    memset(&handleParams, 0, sizeof(handleParams));
    handleParams.dwVersion = NVFBC_CREATE_HANDLE_PARAMS_VER_LOCAL;

    // Per NvFBC.h: eBackend selects capture backend.
    // NVFBC_BACKEND_AUTO=0 (default): auto-select based on env vars.
    // NVFBC_BACKEND_DIRECT=3: capture Vulkan app by PID via DBus (no X11).
    // Per NVIDIA Capture SDK page: "Added direct capture backend. It allows
    // any Vulkan application to be captured from its PID. Works on X11,
    // Wayland, and Vulkan direct-to-display."
    if (m_forceBackend != 0)
    {
        handleParams.eBackend = static_cast<NVFBC_BACKEND_LOCAL>(m_forceBackend);
        std::cerr << "[" << LOG_TAG << "] Forcing backend: " << m_forceBackend
                  << " (3=DIRECT)\n";
    }
    // else: BACKEND_AUTO = 0, already zeroed

    NVFBCSTATUS_LOCAL status = m_state->pFn.nvFBCCreateHandle(
        &m_state->fbcHandle, &handleParams);
    if (status != NVFBC_SUCCESS)
    {
        const char* err = m_state->pFn.nvFBCGetLastErrorStr
            ? m_state->pFn.nvFBCGetLastErrorStr(m_state->fbcHandle)
            : "unknown";
        std::cerr << "[" << LOG_TAG << "] nvFBCCreateHandle failed: "
                  << (err ? err : "unknown") << " (" << NvFBCStatusStr(status) << ")\n";
        return false;
    }
    m_state->handleCreated = true;

    const char* backendName = "AUTO";
    switch (handleParams.eBackend)
    {
    case NVFBC_BACKEND_X11_LOCAL:      backendName = "X11"; break;
    case NVFBC_BACKEND_PIPEWIRE_LOCAL: backendName = "PipeWire"; break;
    case NVFBC_BACKEND_DIRECT_LOCAL:   backendName = "DIRECT"; break;
    default: break;
    }
    std::cerr << "[" << LOG_TAG << "] Handle created: backend=" << backendName << "\n";

    // Query screen status
    // Per NvFBC.h v9.0: NVFBC_GET_STATUS_PARAMS.dwPid is an [in] field.
    // When using NVFBC_BACKEND_DIRECT, the PID must be set here so NvFBC
    // can contact the Vulkan application via DBus to discover capture targets.
    NVFBC_GET_STATUS_PARAMS_LOCAL statusParams;
    memset(&statusParams, 0, sizeof(statusParams));
    statusParams.dwVersion = NVFBC_GET_STATUS_PARAMS_VER_LOCAL;
    if (m_targetPid != 0)
    {
        statusParams.dwPid = m_targetPid;
    }

    status = m_state->pFn.nvFBCGetStatus(m_state->fbcHandle, &statusParams);
    if (status != NVFBC_SUCCESS)
    {
        const char* err = m_state->pFn.nvFBCGetLastErrorStr
            ? m_state->pFn.nvFBCGetLastErrorStr(m_state->fbcHandle)
            : "unknown";
        std::cerr << "[" << LOG_TAG << "] nvFBCGetStatus failed: "
                  << (err ? err : "unknown") << "\n";
        return false;
    }

    if (statusParams.bCanCreateNow == NVFBC_FALSE_LOCAL)
    {
        std::cerr << "[" << LOG_TAG << "] NvFBC: cannot create capture session "
                  << "on this system (bCanCreateNow=false)\n";
        return false;
    }

    std::cerr << "[" << LOG_TAG << "] Screen: "
              << statusParams.screenSize.w << "x" << statusParams.screenSize.h
              << ", canCreate=yes\n";

    // Use native screen resolution if width/height not specified
    if (m_captureWidth == 0 || m_captureHeight == 0)
    {
        m_captureWidth = statusParams.screenSize.w;
        m_captureHeight = statusParams.screenSize.h;
    }

    return true;
}

// ============================================================================
// CreateCaptureSession — CAPTURE_SHARED_CUDA with push model
//
// Push model + bAllowDirectCapture + dwSamplingRateMs=1:
//   With bPushModel=TRUE, dwSamplingRateMs is IGNORED (per NvFBC.h:
//   "Setting this to NVFBC_TRUE will ignore ::dwSamplingRateMs").
//   NvFBC delivers frames whenever it receives a damage event from apps.
//   NOWAIT_IF_NEW_FRAME_READY in GrabFrame returns immediately if no new frame.
//   This is the lowest-latency capture configuration.
//
// bDisableAutoModesetRecovery=TRUE:
//   We handle modeset recovery ourselves via RecreateSession().
//   This avoids NvFBC blocking during display mode changes.
// ============================================================================

bool NvFBCCapture::CreateCaptureSession()
{
    NVFBC_CREATE_CAPTURE_SESSION_PARAMS_LOCAL sessionParams;
    memset(&sessionParams, 0, sizeof(sessionParams));
    sessionParams.dwVersion = NVFBC_CREATE_CAPTURE_SESSION_PARAMS_VER_LOCAL;
    sessionParams.eCaptureType = NVFBC_CAPTURE_SHARED_CUDA_LOCAL;
    sessionParams.bWithCursor = NVFBC_TRUE_LOCAL;
    sessionParams.eTrackingType = NVFBC_TRACKING_DEFAULT_LOCAL;
    sessionParams.bDisableAutoModesetRecovery = NVFBC_TRUE_LOCAL;
    sessionParams.bAllowDirectCapture = NVFBC_TRUE_LOCAL;
    sessionParams.bPushModel = NVFBC_TRUE_LOCAL;
    // NvFBC.h: "Setting [bPushModel] to NVFBC_TRUE will ignore ::dwSamplingRateMs."
    // Value is irrelevant with push model enabled, but set to the NvFBC default (16ms)
    // for documentation clarity. The actual capture rate is driven by damage events.
    sessionParams.dwSamplingRateMs = 16;

    if (m_captureWidth > 0 && m_captureHeight > 0)
    {
        sessionParams.frameSize.w = m_captureWidth;
        sessionParams.frameSize.h = m_captureHeight;
    }

    // NvFBC DIRECT backend: pass target Vulkan application PID.
    // Per NvFBC.h: "Pid of a Vulkan application to capture. Note that the
    // NVFBC_BACKEND_DIRECT backend must have been requested in
    // NVFBC_CREATE_HANDLE_PARAMS::eBackend."
    // Per NVIDIA Capture SDK: "It allows any Vulkan application to be
    // captured from its PID. Works on X11, Wayland, and Vulkan direct-to-display."
    if (m_targetPid != 0)
    {
        sessionParams.dwPid = m_targetPid;
        std::cerr << "[" << LOG_TAG << "] DIRECT capture targeting PID: "
                  << m_targetPid << "\n";
    }

    NVFBCSTATUS_LOCAL status = m_state->pFn.nvFBCCreateCaptureSession(
        m_state->fbcHandle, &sessionParams);
    if (status != NVFBC_SUCCESS)
    {
        const char* err = m_state->pFn.nvFBCGetLastErrorStr
            ? m_state->pFn.nvFBCGetLastErrorStr(m_state->fbcHandle)
            : "unknown";
        std::cerr << "[" << LOG_TAG << "] nvFBCCreateCaptureSession failed: "
                  << (err ? err : "unknown") << " (" << NvFBCStatusStr(status) << ")\n";
        return false;
    }
    m_state->sessionCreated = true;

    std::cerr << "[" << LOG_TAG << "] Capture session created: CAPTURE_SHARED_CUDA, "
              << "push_model=true, sampling=1ms\n";
    return true;
}

// ============================================================================
// SetupCudaCapture — configure NV12 output format
//
// NV12 is the optimal format for NVENC zero-copy:
//   NvFBC captures to NV12 CUdeviceptr → register as NVENC input → encode
//   No pixel format conversion needed. No CPU copy. No PCIe transfer.
// ============================================================================

bool NvFBCCapture::SetupCudaCapture()
{
    NVFBC_TOCUDA_SETUP_PARAMS_LOCAL cudaSetup;
    memset(&cudaSetup, 0, sizeof(cudaSetup));
    cudaSetup.dwVersion = NVFBC_TOCUDA_SETUP_PARAMS_VER_LOCAL;
    cudaSetup.eBufferFormat = NVFBC_BUFFER_FORMAT_NV12_LOCAL;

    NVFBCSTATUS_LOCAL status = m_state->pFn.nvFBCToCudaSetUp(
        m_state->fbcHandle, &cudaSetup);
    if (status != NVFBC_SUCCESS)
    {
        const char* err = m_state->pFn.nvFBCGetLastErrorStr
            ? m_state->pFn.nvFBCGetLastErrorStr(m_state->fbcHandle)
            : "unknown";
        std::cerr << "[" << LOG_TAG << "] nvFBCToCudaSetUp failed: "
                  << (err ? err : "unknown") << " (" << NvFBCStatusStr(status) << ")\n";
        return false;
    }
    m_state->cudaSetupDone = true;

    std::cerr << "[" << LOG_TAG << "] CUDA capture setup: NV12\n";
    return true;
}

// ============================================================================
// GrabFrame — capture one frame from the framebuffer
//
// Uses NOWAIT_IF_NEW_FRAME_READY with push model:
//   - Returns immediately if no new frame (caller should skip encoding)
//   - Captures instantly when a new frame arrives
//   - No stale frame encoding — lowest latency path
//
// Returns NVFBC_ERR_MUST_RECREATE if a modeset occurred — caller should
// call RecreateSession() and retry.
// ============================================================================

bool NvFBCCapture::GrabFrame(FrameInfo& info)
{
    if (!m_initialized.load() || !m_state || !m_state->sessionCreated)
        return false;

    NVFBC_TOCUDA_GRAB_FRAME_PARAMS_LOCAL grabParams;
    memset(&grabParams, 0, sizeof(grabParams));
    grabParams.dwVersion = NVFBC_TOCUDA_GRAB_FRAME_PARAMS_VER_LOCAL;
    grabParams.dwFlags = NVFBC_TOCUDA_GRAB_FLAGS_NOWAIT_IF_NEW_FRAME_READY_LOCAL;

    NVFBC_FRAME_GRAB_INFO_LOCAL frameInfo;
    memset(&frameInfo, 0, sizeof(frameInfo));
    grabParams.pFrameGrabInfo = &frameInfo;

    CUdeviceptr cuDevicePtr = 0;
    grabParams.pCUDADeviceBuffer = &cuDevicePtr;

    NVFBCSTATUS_LOCAL status = m_state->pFn.nvFBCToCudaGrabFrame(
        m_state->fbcHandle, &grabParams);

    if (status == NVFBC_ERR_MUST_RECREATE)
    {
        std::cerr << "[" << LOG_TAG << "] Session must be recreated (modeset)\n";
        return false;  // Caller should call RecreateSession()
    }

    if (status != NVFBC_SUCCESS)
    {
        // Non-fatal: timeout or no new frame available
        return false;
    }

    if (cuDevicePtr == 0 || frameInfo.dwWidth == 0 || frameInfo.dwHeight == 0)
        return false;

    // Update capture dimensions if they changed (e.g., resolution change)
    m_captureWidth = frameInfo.dwWidth;
    m_captureHeight = frameInfo.dwHeight;

    // Fill output info
    info.cudaPtr     = cuDevicePtr;
    info.width       = frameInfo.dwWidth;
    info.height      = frameInfo.dwHeight;
    info.byteSize    = frameInfo.dwByteSize;
    info.timestampUs = frameInfo.ulTimestampUs;
    info.frameNumber = frameInfo.dwCurrentFrame;
    info.isNewFrame  = (frameInfo.bIsNewFrame == NVFBC_TRUE_LOCAL);
    info.missedFrames = frameInfo.dwMissedFrames;

    // Compute pitch from byteSize and height.
    //
    // NvFBC does NOT expose pitch in NVFBC_FRAME_GRAB_INFO — there is no
    // dwPitch or dwStride field. The pitch must be derived from byteSize.
    //
    // For NV12 format: total bytes = pitch * height * 3/2
    //   (Y plane: pitch * height, UV plane: pitch * height/2)
    //   Therefore: pitch = byteSize * 2 / (height * 3)
    //
    // This matches the NvFBCToGLEnc.c reference sample pattern and is
    // required for correct NvEncRegisterResource calls. Passing pitch=0
    // to NVENC causes corrupted or black frames.
    //
    // NVENC PG Section 4.1.2: "pitch — pitch of the input buffer in bytes"
    //
    // FIX: Guard against division by zero — if dwHeight is 0 (e.g., during
    // modeset or before first real frame), this would cause SIGFPE.
    if (frameInfo.dwHeight > 0 && frameInfo.dwByteSize > 0)
    {
        uint32_t denominator = frameInfo.dwHeight * 3;
        if (denominator > 0)
        {
            // NV12: byteSize = pitch * height * 3/2
            // pitch = byteSize * 2 / (height * 3)
            info.pitch = (frameInfo.dwByteSize * 2) / denominator;
        }
        else
        {
            info.pitch = frameInfo.dwWidth;
        }
    }
    else
    {
        // Fallback: assume no padding (pitch = width for NV12 luma plane)
        info.pitch = frameInfo.dwWidth;
    }

    m_frameCounter.fetch_add(1);
    return true;
}

// ============================================================================
// RecreateSession — handle modeset recovery
//
// NvFBC returns NVFBC_ERR_MUST_RECREATE when a display mode change occurs.
// We destroy the capture session and CUDA setup, then recreate them.
// The NvFBC handle itself survives across modesets.
// ============================================================================

bool NvFBCCapture::RecreateSession()
{
    m_sessionRecreations.fetch_add(1);

    std::cerr << "[" << LOG_TAG << "] Recreating capture session (recreation #"
              << m_sessionRecreations.load() << ")\n";

    DestroySession();

    if (!CreateCaptureSession()) return false;
    if (!SetupCudaCapture()) return false;

    std::cerr << "[" << LOG_TAG << "] Session recreated successfully\n";
    return true;
}

// ============================================================================
// Context management — for cross-thread handoff
//
// NvFBC context is bound to one thread at a time. If capture needs to
// move to a different thread (e.g., from main thread to capture thread),
// call ReleaseContext() on the old thread and BindContext() on the new one.
// ============================================================================

bool NvFBCCapture::BindContext()
{
    if (!m_state || !m_state->handleCreated) return false;

    // Safety check: context must have been released before binding on a new thread
    if (!m_contextReleased.load())
    {
        std::cerr << "[" << LOG_TAG << "] BindContext called but context was not released — "
                  "this indicates a thread lifecycle bug\n";
        return false;
    }

    NVFBC_BIND_CONTEXT_PARAMS_LOCAL bindParams;
    memset(&bindParams, 0, sizeof(bindParams));
    bindParams.dwVersion = NVFBC_BIND_CONTEXT_PARAMS_VER_LOCAL;

    NVFBCSTATUS_LOCAL status = m_state->pFn.nvFBCBindContext(
        m_state->fbcHandle, &bindParams);
    if (status != NVFBC_SUCCESS)
    {
        const char* err = m_state->pFn.nvFBCGetLastErrorStr
            ? m_state->pFn.nvFBCGetLastErrorStr(m_state->fbcHandle)
            : "unknown";
        std::cerr << "[" << LOG_TAG << "] nvFBCBindContext failed: "
                  << (err ? err : "unknown") << "\n";
        return false;
    }
    m_contextReleased.store(false);
    return true;
}

bool NvFBCCapture::ReleaseContext()
{
    if (!m_state || !m_state->handleCreated) return false;

    NVFBC_RELEASE_CONTEXT_PARAMS_LOCAL releaseParams;
    memset(&releaseParams, 0, sizeof(releaseParams));
    releaseParams.dwVersion = NVFBC_RELEASE_CONTEXT_PARAMS_VER_LOCAL;

    NVFBCSTATUS_LOCAL status = m_state->pFn.nvFBCReleaseContext(
        m_state->fbcHandle, &releaseParams);
    if (status != NVFBC_SUCCESS)
    {
        std::cerr << "[" << LOG_TAG << "] nvFBCReleaseContext failed\n";
        return false;
    }
    m_contextReleased.store(true);
    return true;
}

// ============================================================================
// Internal cleanup helpers
// ============================================================================

void NvFBCCapture::DestroySession()
{
    if (!m_state) return;

    if (m_state->sessionCreated)
    {
        NVFBC_DESTROY_CAPTURE_SESSION_PARAMS_LOCAL dp;
        memset(&dp, 0, sizeof(dp));
        dp.dwVersion = NVFBC_DESTROY_CAPTURE_SESSION_PARAMS_VER_LOCAL;
        m_state->pFn.nvFBCDestroyCaptureSession(m_state->fbcHandle, &dp);
        m_state->sessionCreated = false;
        m_state->cudaSetupDone = false;
    }
}

void NvFBCCapture::DestroyHandle()
{
    if (!m_state) return;

    if (m_state->handleCreated)
    {
        NVFBC_DESTROY_HANDLE_PARAMS_LOCAL dp;
        memset(&dp, 0, sizeof(dp));
        dp.dwVersion = NVFBC_DESTROY_HANDLE_PARAMS_VER_LOCAL;
        m_state->pFn.nvFBCDestroyHandle(m_state->fbcHandle, &dp);
        m_state->handleCreated = false;
    }
}

} // namespace nsdk::video

#endif // !_WIN32 — Linux NvFBC backend (Windows uses NvFBCCaptureWin.cpp)

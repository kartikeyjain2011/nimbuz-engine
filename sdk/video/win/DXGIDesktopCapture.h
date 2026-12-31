/*
 * NimbusStream SDK — DXGI Desktop Duplication Capture (Windows)
 *
 * NVIDIA-recommended Windows capture path. NvFBC is deprecated on Windows 10+
 * (per NVIDIA Capture SDK page). This uses the native DXGI Desktop Duplication
 * API (IDXGIOutputDuplication) introduced in Windows 8, which is what Sunshine,
 * NVIDIA's AppEncD3D11 sample, and AMD's AMFDisplayCapture all use on Windows.
 *
 * Pipeline (zero-copy on NVIDIA GPU):
 *   IDXGIOutputDuplication::AcquireNextFrame → ID3D11Texture2D (BGRA, GPU)
 *   → ID3D11VideoProcessor BGRA→NV12 conversion (hardware color space conversion)
 *   → cuGraphicsD3D11RegisterResource → cuGraphicsMapResources
 *   → cuGraphicsSubResourceGetMappedArray / cuMemcpy2D → CUdeviceptr (NV12)
 *   → NVENC encode (existing VideoEncodeEngine CUDA path)
 *
 * The class exposes the SAME FrameInfo struct and GrabFrame() contract as
 * NvFBCCapture, so AVStreamer::CaptureVideo() works unchanged on both platforms.
 *
 * AMD reference: RemoteDesktopServerWin.h (DeviceDX11 + AMFDisplayCapture)
 *   - AMD uses AMFContext→CreateComponent("AMFDisplayCapture") on DX11 device
 *   - We use DXGI Desktop Duplication directly + CUDA-D3D11 interop
 *   - Same pattern: D3D11 device → capture → GPU memory → encoder
 *
 * Requires: d3d11.lib, dxgi.lib (Windows SDK system libraries)
 * CUDA interop: cuGraphicsD3D11RegisterResource (CUDA Driver API)
 *
 * Namespace: nsdk::video
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32

#include <cstdint>
#include <cstddef>
#include <atomic>
#include <mutex>
#include <memory>
#include <chrono>

#include <cuda.h>

// Forward declarations to keep D3D11/DXGI headers out of this header
struct ID3D11Device;
struct ID3D11DeviceContext;
struct IDXGIOutputDuplication;
struct ID3D11Texture2D;

namespace nsdk::video
{
    class DXGIDesktopCapture
    {
    public:
        explicit DXGIDesktopCapture(CUcontext cudaCtx);
        ~DXGIDesktopCapture();

        DXGIDesktopCapture(const DXGIDesktopCapture&) = delete;
        DXGIDesktopCapture& operator=(const DXGIDesktopCapture&) = delete;

        // Same FrameInfo as NvFBCCapture for API compatibility
        struct FrameInfo
        {
            CUdeviceptr     cudaPtr     = 0;        ///< CUDA device pointer to NV12 frame
            uint32_t        width       = 0;        ///< Frame width in pixels
            uint32_t        height      = 0;        ///< Frame height in pixels
            uint32_t        pitch       = 0;        ///< Row stride in bytes (NV12: width aligned)
            uint32_t        byteSize    = 0;        ///< Total frame size in bytes (NV12: pitch * height * 3/2)
            uint64_t        timestampUs = 0;        ///< Capture timestamp (microseconds)
            uint32_t        frameNumber = 0;        ///< Incremental frame ID
            bool            isNewFrame  = false;    ///< True if content changed since last grab
            uint32_t        missedFrames = 0;       ///< Frames missed since last grab
        };

        /// Initialize DXGI Desktop Duplication on the specified NVIDIA adapter.
        /// Creates D3D11 device, duplicates the primary output, allocates the
        /// NV12 staging texture and CUDA interop resources.
        bool Init(uint32_t width, uint32_t height, uint32_t fps);

        /// Two-phase init (matches NvFBCCapture contract for AVStreamer):
        /// Phase 1 (main thread): create D3D11 device + duplication
        bool LoadAndCheckStatus(uint32_t width, uint32_t height, uint32_t fps);
        /// Phase 2 (capture thread): register CUDA interop resources
        bool InitOnCaptureThread();

        /// Grab one frame. Blocks up to frame-interval timeout.
        /// Returns false on timeout (no new frame) or error.
        /// On DXGI_ERROR_ACCESS_LOST, caller should call RecreateSession().
        bool GrabFrame(FrameInfo& info);

        /// Release DXGI + D3D11 + CUDA resources.
        void Terminate();

        /// Destroy duplication session but keep D3D11 device alive.
        /// Matches NvFBCCapture::DestroySessionKeepHandle() lifecycle.
        void DestroySessionKeepHandle();

        /// Context management (no-ops for DXGI — included for API compat).
        /// NvFBC requires explicit thread binding; DXGI does not.
        bool BindContext() { return true; }
        bool ReleaseContext() { return true; }

        bool IsInitialized() const { return m_initialized.load(); }
        uint32_t GetWidth() const { return m_captureWidth; }
        uint32_t GetHeight() const { return m_captureHeight; }
        uint32_t GetTargetFPS() const { return m_targetFPS; }

        // NvFBCCapture-compat stubs (not applicable to DXGI DD)
        void SetTargetPid(uint32_t) {}
        void SetBackend(uint32_t) {}
        bool RecreateSession() { return Init(m_captureWidth, m_captureHeight, m_targetFPS); }

    private:
        bool CreateD3D11Device();
        bool CreateDuplication();
        bool CreateStagingTexture();
        bool RegisterCudaInterop();
        void ReleaseDuplication();

        // Opaque D3D11/DXGI state (keeps Windows headers out of this header)
        struct D3D11State;
        std::unique_ptr<D3D11State> m_state;

        CUcontext               m_cudaCtx       = nullptr;
        uint32_t                m_captureWidth   = 0;
        uint32_t                m_captureHeight  = 0;
        uint32_t                m_targetFPS      = 60;

        std::atomic<bool>       m_initialized{false};
        std::atomic<uint32_t>   m_frameCounter{0};

        // CUDA interop
        CUdeviceptr             m_cudaNV12Buffer = 0;
        size_t                  m_cudaNV12Pitch  = 0;
        size_t                  m_cudaNV12Size   = 0;

        // Timing
        std::chrono::steady_clock::time_point m_lastGrabTime{};
    };

} // namespace nsdk::video

#endif // _WIN32

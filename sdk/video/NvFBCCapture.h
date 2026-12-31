/*
 * NimbusStream SDK — NvFBC CUDA Frame Capture
 *
 * AMD reference: sdk/video/DesktopCapture.h (AMFDisplayCapture component)
 *   - Captures desktop framebuffer via AMD's DirectCapture
 *   - Delivers frames as AMFSurface in GPU memory
 *
 * NVIDIA equivalent: NvFBC CAPTURE_SHARED_CUDA
 *   - Captures X11/Wayland framebuffer directly from GPU
 *   - Delivers frames as CUdeviceptr in VRAM (NV12 format)
 *   - Zero-copy path to NVENC: NvFBC → CUdeviceptr → NvEncRegisterResource
 *
 * NvFBC API reference: backend/nimbus-stream/include/NvFBC.h
 * NvFBC capture reference: backend/nimbus-stream/src/nvfbc_cuda_capture.cpp
 * Steering guide: .kiro/steering/nvidia-sdk-reference.md
 *
 * Namespace: nsdk::video
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>
#include <cstddef>
#include <atomic>
#include <mutex>
#include <functional>
#include <memory>

// CUDA types — require CUDA Toolkit (matches NVIDIA Video Codec SDK pattern)
// See: https://github.com/NVIDIA/video-sdk-samples/blob/master/Samples/NvCodec/NvEncoder/NvEncoderCuda.h
#include <cuda.h>

namespace nsdk::video
{

    // =========================================================================
    // NvFBCCapture — NvFBC CUDA framebuffer capture
    //
    // Lifecycle:
    //   1. Construct with CUDA context
    //   2. Init(width, height, fps) — loads libnvidia-fbc.so, creates session
    //   3. GrabFrame() — captures one frame, returns CUdeviceptr to NV12 data
    //   4. Terminate() — destroys session, unloads library
    //
    // Thread safety:
    //   - Init/Terminate must be called from the same thread (NvFBC requirement)
    //   - GrabFrame must be called from the thread that called Init
    //   - NvFBC context is bound to one thread at a time
    //   - Use BindContext/ReleaseContext for cross-thread handoff
    // =========================================================================

    class NvFBCCapture
    {
    public:
        explicit NvFBCCapture(CUcontext cudaCtx);
        ~NvFBCCapture();

        // Non-copyable, non-movable (owns GPU resources)
        NvFBCCapture(const NvFBCCapture&) = delete;
        NvFBCCapture& operator=(const NvFBCCapture&) = delete;

        // ── Lifecycle ────────────────────────────────────────────────────

        /// Initialize NvFBC capture session.
        /// @param width   Desired capture width (0 = native screen resolution)
        /// @param height  Desired capture height (0 = native screen resolution)
        /// @param fps     Target capture FPS (used for push model sampling rate)
        /// @return true on success
        bool Init(uint32_t width, uint32_t height, uint32_t fps);

        /// Set target PID for NvFBC DIRECT backend capture.
        /// When set, NvFBC will contact this Vulkan application via DBus
        /// to establish a direct capture session (no X11 needed).
        /// Per NvFBC.h: NVFBC_BACKEND_DIRECT "lets an NvFBC client contact
        /// a Vulkan application through its pid via DBus without involving
        /// a display server."
        /// Must be called BEFORE Init() or LoadAndCheckStatus().
        /// @param pid  PID of the Vulkan application (e.g., gamescope)
        void SetTargetPid(uint32_t pid) { m_targetPid = pid; }

        /// Force a specific NvFBC backend (DIRECT, X11, etc.)
        /// Per NvFBC.h: NVFBC_BACKEND_AUTO=0, X11=1, PIPEWIRE=2, DIRECT=3
        /// When 0 (default), NvFBC auto-selects based on env vars.
        void SetBackend(uint32_t backend) { m_forceBackend = backend; }

        /// Two-phase init for cross-thread capture (NVIDIA threading model):
        ///
        /// Phase 1 (main thread): Load NvFBC library, create handle, check status.
        ///   Releases NvFBC context so the capture thread can bind it.
        ///   Per NvFBC.h: "If an application needs to use an FBC handle from a
        ///   different thread, it must first unbind the context from the current
        ///   thread using NvFBCReleaseContext, then bind it to the new thread
        ///   using NvFBCBindContext."
        bool LoadAndCheckStatus(uint32_t width, uint32_t height, uint32_t fps);

        /// Phase 2 (capture thread): Create capture session + CUDA setup.
        ///   MUST be called from the thread that will call GrabFrame().
        ///   Per NvFBC.h: GLX context is bound to the creating thread.
        bool InitOnCaptureThread();

        /// Destroy capture session but keep the NvFBC handle and library loaded.
        /// Called when the capture thread stops (all clients disconnected).
        /// Resets m_initialized so the next InitOnCaptureThread() on a new
        /// thread properly re-binds context and re-creates the session.
        ///
        /// Per NvFBC.h: The handle survives across session destroy/create cycles.
        /// Per AMD pattern: Capture session is destroyed when no clients remain,
        /// recreated when a new client subscribes.
        ///
        /// MUST be called from the capture thread (same thread that called
        /// InitOnCaptureThread) BEFORE ReleaseContext().
        void DestroySessionKeepHandle();

        /// Destroy capture session and release all resources.
        void Terminate();

        /// @return true if Init() succeeded and Terminate() has not been called
        bool IsInitialized() const { return m_initialized.load(); }

        // ── Frame Capture ────────────────────────────────────────────────

        /// Captured frame info returned by GrabFrame()
        ///
        /// NvFBC does NOT expose pitch in NVFBC_FRAME_GRAB_INFO.
        /// Per NvFBC SDK: pitch is computed from byteSize and height.
        /// For NV12: pitch = byteSize / (height * 3 / 2)
        /// This matches the NvFBCToGLEnc.c reference sample pattern.
        struct FrameInfo
        {
            CUdeviceptr     cudaPtr     = 0;        ///< CUDA device pointer to NV12 frame
            uint32_t        width       = 0;        ///< Frame width in pixels
            uint32_t        height      = 0;        ///< Frame height in pixels
            uint32_t        pitch       = 0;        ///< Row stride in bytes (NV12: byteSize / (height*3/2))
            uint32_t        byteSize    = 0;        ///< Total frame size in bytes (NV12: pitch * height * 3/2)
            uint64_t        timestampUs = 0;        ///< Capture timestamp (microseconds)
            uint32_t        frameNumber = 0;        ///< Incremental frame ID
            bool            isNewFrame  = false;    ///< True if content changed since last grab
            uint32_t        missedFrames = 0;       ///< Frames missed since last grab
        };

        /// Grab one frame from the framebuffer.
        /// Uses NOWAIT_IF_NEW_FRAME_READY flag with push model for lowest latency.
        /// @param[out] info  Filled with frame data on success
        /// @return true on success, false on timeout/error
        bool GrabFrame(FrameInfo& info);

        // ── Session Recreation ───────────────────────────────────────────

        /// Recreate the capture session (required after modeset events).
        /// NvFBC returns NVFBC_ERR_MUST_RECREATE when a display mode change
        /// occurs and bDisableAutoModesetRecovery was set.
        bool RecreateSession();

        // ── Context Management ───────────────────────────────────────────

        /// Bind NvFBC context to the current thread.
        /// Required when handing off capture to a different thread.
        bool BindContext();

        /// Release NvFBC context from the current thread.
        bool ReleaseContext();

        // ── Accessors ────────────────────────────────────────────────────

        uint32_t GetWidth() const { return m_captureWidth; }
        uint32_t GetHeight() const { return m_captureHeight; }
        uint32_t GetTargetFPS() const { return m_targetFPS; }

        /// Change the capture pacing rate. Call on the capture thread between
        /// GrabFrame() calls; the next grab restarts its deadline clock.
        void SetTargetFPS(uint32_t fps)
        {
            if (fps == 0 || fps == m_targetFPS) return;
            m_targetFPS = fps;
            m_pacingResetPending = true;
        }

        /// Change the capture (= encode) size. Takes effect at the next
        /// RecreateSession(); call both on the capture thread.
        void SetCaptureSize(uint32_t width, uint32_t height)
        {
            if (width == 0 || height == 0) return;
            m_captureWidth = width;
            m_captureHeight = height;
            m_pacingResetPending = true;
        }

        /// Deliver 10-bit HDR10 frames (BT.2020 + PQ, NVENC ABGR10) instead of
        /// 8-bit SDR BGRA. Windows only. Takes effect at the next
        /// RecreateSession(); call both on the capture thread.
        void SetHdrOutput(bool enable) { m_hdrOutput = enable; }

        /// Total frames successfully grabbed since Init (for capture self-test / stats).
        uint32_t GetFrameCount() const { return m_frameCounter.load(); }
        /// Number of session recreations (ACCESS_LOST / modeset recovery).
        uint32_t GetSessionRecreations() const { return m_sessionRecreations.load(); }

    private:
        bool LoadNvFBCLibrary();
        bool CreateNvFBCHandle();
        bool CreateCaptureSession();
        bool SetupCudaCapture();
        void DestroySession();
        void DestroyHandle();
#ifdef _WIN32
        // Windows-only (DXGI Desktop Duplication backend): read-only diagnostic
        // that enumerates all adapters/outputs to locate the active desktop head
        // when the NVIDIA vGPU display is not attached. Defined in NvFBCCaptureWin.cpp.
        void DiagnoseAllOutputs();
#endif

    private:
        // Opaque NvFBC state (keeps NvFBC.h out of this header)
        struct NvFBCState;
        std::unique_ptr<NvFBCState> m_state;

        // CUDA context (not owned — caller manages lifetime)
        CUcontext                   m_cudaCtx = nullptr;

        // Configuration
        uint32_t                    m_captureWidth  = 0;
        uint32_t                    m_captureHeight = 0;
        uint32_t                    m_targetFPS     = 60;
        bool                        m_hdrOutput     = false;
        bool                        m_pacingResetPending = false;  ///< SetTargetFPS changed the period
        uint32_t                    m_targetPid     = 0;  ///< PID for DIRECT backend (0 = auto)
        uint32_t                    m_forceBackend  = 0;  ///< 0=AUTO, 3=DIRECT

        // State
        std::atomic<bool>           m_initialized{false};
        std::atomic<bool>           m_contextReleased{false};  // Set after ReleaseContext, cleared after BindContext
        std::atomic<uint32_t>       m_frameCounter{0};
        std::atomic<uint32_t>       m_sessionRecreations{0};
    };

} // namespace nsdk::video

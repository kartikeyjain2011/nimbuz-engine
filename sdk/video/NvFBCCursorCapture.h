/*
 * NimbusStream SDK — NvFBC Cursor Shape/Position Capture
 * AMD ref: sdk/video/ (cursor overlay equivalent)
 * Namespace: nsdk::video
 *
 * Captures the hardware cursor shape, position, and visibility
 * separately from the desktop framebuffer. This enables client-side
 * cursor rendering for lower perceived input latency.
 *
 * The cursor bitmap is extracted from NvFBC grab frame info and
 * sent to the client via the control channel. The client composites
 * the cursor locally at the latest mouse position, avoiding the
 * encode/decode/display pipeline latency for cursor movement.
 *
 * GPU: NVIDIA (NvFBC Capture SDK)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "Defines.h"

#include <cuda.h>
#include <NvFBC.h>

#include <cstdint>
#include <vector>
#include <mutex>

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // NvFBCCursorCapture — separate cursor shape/position capture
    //
    // AMD equivalent: cursor overlay extraction from Desktop Duplication.
    // NvFBC provides cursor visibility and composition state via
    // NVFBC_FRAME_GRAB_INFO. For client-side cursor rendering, we
    // disable NvFBC cursor composition and track cursor state separately.
    //
    // Usage:
    //   1. Construct with CUcontext
    //   2. Init() — set up NvFBC session for cursor tracking
    //   3. GetCursorData() — extract current cursor bitmap and position
    //   4. Terminate() — cleanup
    // ─────────────────────────────────────────────────────────────────────────

    class NvFBCCursorCapture
    {
    public:
        explicit NvFBCCursorCapture(CUcontext cudaCtx);
        ~NvFBCCursorCapture();

        NvFBCCursorCapture(const NvFBCCursorCapture&) = delete;
        NvFBCCursorCapture& operator=(const NvFBCCursorCapture&) = delete;

        // ── Lifecycle ────────────────────────────────────────────────────────

        /// Initialize cursor capture session.
        bool Init();

        /// Extract current cursor shape and position.
        /// @param bitmap    Output: pointer to ARGB cursor bitmap data
        /// @param width     Output: cursor bitmap width in pixels
        /// @param height    Output: cursor bitmap height in pixels
        /// @param pitch     Output: cursor bitmap pitch in bytes
        /// @param hotspotX  Output: cursor hotspot X offset
        /// @param hotspotY  Output: cursor hotspot Y offset
        /// @param visible   Output: whether the cursor is currently visible
        bool GetCursorData(uint8_t** bitmap, int& width, int& height,
                           int& pitch, int& hotspotX, int& hotspotY,
                           bool& visible);

        /// Destroy cursor capture session and release resources.
        void Terminate();

        inline bool IsInitialized() const noexcept { return m_Initialized; }

    private:
        // NvFBC API
        NVFBC_API_FUNCTION_LIST     m_NvFBCFn       = {};
        NVFBC_SESSION_HANDLE        m_Session       = 0;
        void*                       m_LibHandle     = nullptr;

        // CUDA
        CUcontext                   m_CudaCtx       = nullptr;

        // Cursor bitmap storage
        std::vector<uint8_t>        m_CursorBitmap;
        int                         m_CursorWidth   = 0;
        int                         m_CursorHeight  = 0;
        int                         m_CursorPitch   = 0;
        int                         m_HotspotX      = 0;
        int                         m_HotspotY      = 0;
        bool                        m_CursorVisible = false;

        // State
        bool                        m_Initialized   = false;

        mutable std::recursive_mutex    m_Guard; // AMD: AMFCriticalSection (recursive)
    };

} // namespace nsdk::video

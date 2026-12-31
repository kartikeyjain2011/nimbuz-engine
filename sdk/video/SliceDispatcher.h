/*
 * NimbusStream SDK — Priority-Weighted NVENC Slice Dispatcher
 *
 * Patent 5 Implementation: Sub-Frame Encoding
 *
 * PATENT DIFFERENTIATION FROM NVIDIA/SONY sub-frame approaches:
 * ==============================================================
 * NVIDIA (Split Frame Encoding): Auto-splits frame across multiple NVENC
 * engines for parallel encode. Transparent to the application. Only works
 * on GPUs with 2+ NVENCs (Ada+) at specific resolutions.
 *
 * Sony US20220401835 ("overlapping scan-in"): Encodes slices as scanlines
 * arrive from the GPU render pipeline. Requires tight coupling with the
 * game's render pipeline (not applicable to capture-based streaming).
 *
 * OUR APPROACH (Priority-Weighted Hardware Slice Dispatch):
 * We use NVENC's native slice-mode encoding (NV_ENC_CONFIG::sliceMode)
 * to split each frame into N horizontal slices. Each slice is encoded
 * independently and dispatched over WebRTC as soon as it's ready.
 *
 * The KEY DIFFERENTIATION is PRIORITY WEIGHTING:
 *   - We analyze frame content to assign priority to each slice region
 *   - High-priority slices (game HUD, crosshair area, center of action)
 *     get more bits and are dispatched first
 *   - Low-priority slices (sky, static UI borders) get fewer bits
 *   - This is done via NVENC's per-slice QP map (emphasis map mode)
 *
 * Integration:
 *   - VideoEncodeEngine configures sliceMode at init
 *   - SliceDispatcher receives encoded slices from NVENC output
 *   - Each slice is immediately packetized and sent via WebRTC
 *   - Client reassembles slices into full frame before decode
 *   - LatencyBudgetController enables/disables based on jitter state
 *
 * Namespace: nsdk::video
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>
#include <vector>
#include <array>
#include <functional>
#include <atomic>
#include <mutex>

namespace nsdk::video
{
    // ── Slice Priority ───────────────────────────────────────────────────

    enum class SlicePriority : uint8_t
    {
        CRITICAL = 0,   // HUD, crosshair, center of action — dispatch first
        HIGH = 1,       // Active gameplay area — dispatch second
        NORMAL = 2,     // General content — standard dispatch
        LOW = 3,        // Static borders, sky — dispatch last
    };

    // ── Slice Descriptor ─────────────────────────────────────────────────

    struct SliceDescriptor
    {
        uint32_t sliceIndex;        // 0-based slice index (top to bottom)
        uint32_t totalSlices;       // Total slices in this frame
        uint32_t yOffset;           // Pixel row offset of this slice
        uint32_t height;            // Pixel height of this slice
        SlicePriority priority;     // Dispatch priority
        int8_t qpDelta;            // QP adjustment (-5 to +5, negative = more bits)
    };

    // ── Encoded Slice ────────────────────────────────────────────────────

    struct EncodedSlice
    {
        uint32_t sliceIndex;
        uint32_t totalSlices;
        SlicePriority priority;
        const uint8_t* data;        // Encoded NALU data for this slice
        uint32_t dataSize;          // Size in bytes
        int64_t pts;                // Presentation timestamp (same for all slices in frame)
        uint32_t frameWidth;
        uint32_t frameHeight;
        uint32_t sliceYOffset;
        uint32_t sliceHeight;
        bool isKeyframe;
    };

    // ── Dispatch Callback ────────────────────────────────────────────────
    // Called for each encoded slice in priority order.
    // The transport layer sends each slice immediately via WebRTC.
    using SliceDispatchCallback = std::function<void(const EncodedSlice& slice)>;

    // ── Priority Region Definition ───────────────────────────────────────
    // Defines which vertical regions of the frame are high-priority.
    // Default: center 40% of frame is HIGH priority (typical FPS crosshair area).

    struct PriorityRegion
    {
        float yStartNorm;   // 0.0 - 1.0 (normalized Y start)
        float yEndNorm;     // 0.0 - 1.0 (normalized Y end)
        SlicePriority priority;
    };

    // ── Slice Dispatcher ─────────────────────────────────────────────────

    class SliceDispatcher
    {
    public:
        SliceDispatcher();
        ~SliceDispatcher();

        /// Configure the dispatcher.
        /// @param sliceCount Number of horizontal slices (2, 4, or 8)
        /// @param frameWidth Frame width in pixels
        /// @param frameHeight Frame height in pixels
        bool Init(uint32_t sliceCount, uint32_t frameWidth, uint32_t frameHeight);

        /// Terminate and release resources.
        void Terminate();

        /// Set the callback for dispatching encoded slices.
        void SetDispatchCallback(SliceDispatchCallback cb);

        /// Set priority regions (overrides default center-weighted priority).
        void SetPriorityRegions(const std::vector<PriorityRegion>& regions);

        /// Get the slice descriptors for configuring NVENC's emphasis map.
        /// Returns per-macroblock QP delta map based on slice priorities.
        std::vector<SliceDescriptor> GetSliceDescriptors() const;

        /// Get the QP delta map for NVENC emphasis map mode.
        /// Size: (frameWidth/16) * (frameHeight/16) entries.
        /// Each entry is an int8_t QP delta (-5 to +5).
        std::vector<int8_t> GetEmphasisQpMap() const;

        /// Process a fully encoded frame's bitstream and dispatch slices.
        /// The bitstream contains slice NALUs separated by start codes.
        /// Slices are dispatched in priority order (not top-to-bottom).
        void DispatchFrame(const uint8_t* bitstream, uint32_t bitstreamSize,
                           int64_t pts, bool isKeyframe);

        /// Check if slice dispatch is currently enabled.
        bool IsEnabled() const { return m_Enabled.load(); }

        /// Enable/disable slice dispatch (controlled by LatencyBudgetController).
        void SetEnabled(bool enabled) { m_Enabled.store(enabled); }

        /// Get the configured slice count.
        uint32_t GetSliceCount() const { return m_SliceCount; }

    private:
        /// Determine priority for a given slice based on its Y position.
        SlicePriority GetSlicePriority(uint32_t sliceIndex) const;

        /// Parse NVENC bitstream into individual slice NALUs.
        /// NVENC with sliceMode outputs one NALU per slice, separated by
        /// Annex B start codes (0x00000001).
        std::vector<std::pair<const uint8_t*, uint32_t>> ParseSliceNALUs(
            const uint8_t* bitstream, uint32_t size) const;

    private:
        mutable std::mutex m_Guard;
        std::atomic<bool> m_Enabled{false};

        uint32_t m_SliceCount = 1;
        uint32_t m_FrameWidth = 0;
        uint32_t m_FrameHeight = 0;
        uint32_t m_SliceHeight = 0;  // Height per slice (frameHeight / sliceCount)

        std::vector<PriorityRegion> m_PriorityRegions;
        SliceDispatchCallback m_DispatchCb;

        // Pre-computed slice descriptors
        std::vector<SliceDescriptor> m_Descriptors;

        // Dispatch order (sorted by priority, then by index)
        std::vector<uint32_t> m_DispatchOrder;
    };

} // namespace nsdk::video

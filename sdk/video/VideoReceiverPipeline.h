/*
 * NimbusStream SDK — Abstract Video Receiver Pipeline
 *
 * AMD ref: sdk/video/VideoReceiverPipeline.h
 * AMD equivalent: ssdk::video::VideoReceiverPipeline
 * Namespace: nsdk::video
 *
 * Abstract client-side receive pipeline. Stores codec init state
 * and defines the interface for submitting compressed video data
 * for decoding. Concrete implementations (VideoReceiverPipelinePC,
 * VideoReceiverAndroid) handle platform-specific decode + present.
 *
 * GPU: NVIDIA (NVDEC)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "Defines.h"
#include "transports/transport-common/Video.h"
#include "transports/transport-common/Transport.h"

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // VideoReceiverPipeline — abstract client-side video receive pipeline
    //
    // AMD equivalent: ssdk::video::VideoReceiverPipeline
    //   - Stores codec, resolution, viewport, bitDepth, init block
    //   - OnInputChanged: called when codec/resolution changes
    //   - SubmitInput: pure virtual — concrete pipelines decode + present
    //
    // Concrete subclasses:
    //   - VideoReceiverPipelinePC (PC: NVDEC → D3D11/Vulkan present)
    //   - VideoReceiverAndroid (Android: MediaCodec → SurfaceView)
    // ─────────────────────────────────────────────────────────────────────────

    class VideoReceiverPipeline
    {
    public:
        virtual ~VideoReceiverPipeline() = default;

        /// Called when the server sends a new init block (codec change,
        /// resolution change, or initial stream setup).
        /// Stores all parameters and returns true on success.
        virtual bool OnInputChanged(
            const char* codec,
            transport_common::InitID initID,
            const NSize& resolution,
            const NRect& viewport,
            uint32_t bitDepth,
            bool stereoscopic,
            bool foveated,
            const void* initBlock,
            size_t initBlockSize);

        /// Submit compressed video data for decoding.
        /// @param data           Compressed NAL units / OBU data
        /// @param size           Size in bytes
        /// @param subframeType   IDR/I/P/B classification
        /// @param discontinuity  True if this is the first frame after a gap
        virtual bool SubmitInput(
            const void* data,
            size_t size,
            transport_common::VideoFrame::SubframeType subframeType,
            bool discontinuity) = 0;

        /// Retrieve the stored init block for re-initialization.
        bool GetLastInitBlock(std::vector<uint8_t>& outBlock) const;

        // ── Accessors ────────────────────────────────────────────────────────

        inline const std::string& GetCodec() const noexcept { return m_Codec; }
        inline const NSize& GetResolution() const noexcept { return m_Resolution; }
        inline const NRect& GetViewport() const noexcept { return m_Viewport; }
        inline uint32_t GetBitDepth() const noexcept { return m_BitDepth; }
        inline transport_common::InitID GetInitID() const noexcept { return m_InitID; }

    protected:
        VideoReceiverPipeline() = default;

        std::string                     m_Codec;
        NSize                           m_Resolution    = {};
        NRect                           m_Viewport      = {};
        uint32_t                        m_BitDepth      = 8;
        transport_common::InitID        m_InitID        = transport_common::INVALID_INIT_ID;
        std::vector<uint8_t>            m_InitBlock;
        bool                            m_Stereoscopic  = false;
        bool                            m_Foveated      = false;

        mutable std::recursive_mutex    m_Guard; // AMD: AMFCriticalSection (recursive)
    };

} // namespace nsdk::video

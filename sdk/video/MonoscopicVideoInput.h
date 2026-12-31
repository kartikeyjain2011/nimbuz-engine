/*
 * NimbusStream SDK — Monoscopic Video Input (Client Pipeline)
 *
 * AMD ref: sdk/video/MonoscopicVideoInput.h
 * AMD equivalent: ssdk::video::MonoscopicVideoInput
 * Namespace: nsdk::video
 *
 * Client-side pipeline: receives compressed frames → NVDEC decode →
 * deliver decoded CUDA surfaces to a consumer (presenter, compositor).
 *
 * The Consumer interface receives decoded frames as CUdeviceptr surfaces
 * for zero-copy presentation via D3D11/Vulkan interop or direct display.
 *
 * GPU: NVIDIA (NVDEC + CUDA)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "Defines.h"
#include "decoders/VideoDecodeEngine.h"

#include <cuda.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // MonoscopicVideoInput — client-side recv → decode → present pipeline
    //
    // AMD equivalent: ssdk::video::MonoscopicVideoInput
    //   - Wraps VideoDecodeEngine (NVDEC)
    //   - Consumer callback for decoded frame delivery
    //   - Input queue + pump thread for async decode
    //
    // Lifecycle:
    //   1. Construct with CUcontext and Consumer
    //   2. Init(codec, resolution, ...) — create decoder
    //   3. SubmitInput() loop — queue compressed frames
    //   4. PumpFrames() thread — decode + deliver to consumer
    //   5. Terminate() — stop pump, destroy decoder
    // ─────────────────────────────────────────────────────────────────────────

    class MonoscopicVideoInput
    {
    public:
        typedef std::shared_ptr<MonoscopicVideoInput> Ptr;

        /// Consumer interface — receives decoded video frames.
        class Consumer
        {
        public:
            virtual ~Consumer() = default;

            /// Called when a decoded frame is available.
            /// @param frame  CUdeviceptr to decoded NV12/P010 surface
            /// @param pitch  Pitch of the decoded surface in bytes
            /// @param pts    Presentation timestamp (microseconds)
            virtual void OnVideoFrame(CUdeviceptr frame, uint32_t pitch, npts pts) = 0;
        };

    public:
        /// @param ctx   CUDA context for NVDEC operations
        /// @param sink  Consumer that receives decoded frames
        MonoscopicVideoInput(CUcontext ctx, Consumer& sink);
        virtual ~MonoscopicVideoInput();

        MonoscopicVideoInput(const MonoscopicVideoInput&) = delete;
        MonoscopicVideoInput& operator=(const MonoscopicVideoInput&) = delete;

        /// Initialize the decoder for the given codec and parameters.
        /// @param codec      Codec string ("avc", "hevc", "av1")
        /// @param resolution Stream resolution
        /// @param bitDepth   Bit depth (8 or 10)
        /// @param frameRate  Target frame rate (for decoder hints)
        /// @param initBlock  SPS/PPS or SeqHdr data
        /// @param initSize   Size of init block in bytes
        bool Init(const char* codec,
                  const NSize& resolution,
                  uint32_t bitDepth,
                  uint32_t frameRate,
                  const void* initBlock,
                  size_t initSize);

        /// Stop the pump thread and destroy the decoder.
        void Terminate();

        /// Queue compressed video data for decoding.
        /// @param data           Compressed NAL units / OBU data
        /// @param size           Size in bytes
        /// @param frameType      IDR/I/P/B classification
        /// @param discontinuity  True if this is the first frame after a gap
        bool SubmitInput(const void* data,
                         size_t size,
                         transport_common::VideoFrame::SubframeType frameType,
                         bool discontinuity);

        // ── Accessors ────────────────────────────────────────────────────────

        inline bool IsInitialized() const noexcept { return m_Initialized; }

    protected:
        /// Create the appropriate decoder based on codec string.
        /// Virtual so Android subclass can override with MediaCodecDecoder.
        virtual VideoDecodeEngine::Ptr CreateDecoder(const char* codec);

    private:
        /// Pump thread function: dequeues frames, submits to decoder,
        /// queries output, delivers to consumer.
        void PumpFrames();

    private:
        struct InputFrame
        {
            std::vector<uint8_t>                            data;
            transport_common::VideoFrame::SubframeType      frameType;
            bool                                            discontinuity;
        };

        VideoDecodeEngine::Ptr          m_Decoder;
        Consumer&                       m_Sink;
        CUcontext                       m_CudaCtx;

        // Input queue
        std::deque<InputFrame>          m_InputQueue;
        std::recursive_mutex            m_QueueGuard; // AMD: AMFCriticalSection (recursive)
        std::condition_variable_any     m_QueueCV;

        // Pump thread
        std::thread                     m_PumpThread;
        std::atomic<bool>               m_Running{false};

        bool                            m_Initialized   = false;
        mutable std::recursive_mutex    m_Guard; // AMD: AMFCriticalSection (recursive)
    };

} // namespace nsdk::video

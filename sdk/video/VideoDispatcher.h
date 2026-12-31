/*
 * NimbusStream SDK — Video Dispatcher (Client-Side)
 *
 * AMD ref: sdk/video/VideoDispatcher.h
 * AMD equivalent: ssdk::video::VideoDispatcher
 * Namespace: nsdk::video
 *
 * Client-side component that receives video data from the transport
 * layer and dispatches it to the VideoReceiverPipeline for decoding
 * and presentation.
 *
 * Implements ClientTransport::VideoReceiverCallback to receive:
 *   - OnVideoInit: codec init block (SPS/PPS, VPS+SPS+PPS, SeqHdr)
 *   - OnVideoFrame: encoded video subframes
 *   - OnVideoServerStats: server-side statistics
 *
 * GPU: NVIDIA (NVDEC decode pipeline)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "Defines.h"
#include "transports/transport-common/ClientTransport.h"

#include <cstdint>
#include <mutex>

namespace nsdk::video
{
    // Forward declaration
    class VideoReceiverPipeline;

    // ─────────────────────────────────────────────────────────────────────────
    // VideoDispatcher — transport → decode pipeline bridge
    //
    // AMD equivalent: ssdk::video::VideoDispatcher
    //   - Implements ClientTransport::VideoReceiverCallback
    //   - Forwards init blocks to pipeline->OnInputChanged
    //   - Forwards encoded frames to pipeline->SubmitInput
    //   - Stores server-side stats for query
    //
    // Usage:
    //   1. Create VideoDispatcher with a VideoReceiverPipeline
    //   2. Register as VideoReceiverCallback on ClientTransport
    //   3. Transport calls OnVideoInit/OnVideoFrame as data arrives
    //   4. Dispatcher forwards to pipeline for decode + present
    // ─────────────────────────────────────────────────────────────────────────

    class VideoDispatcher : public transport_common::ClientTransport::VideoReceiverCallback
    {
    public:
        typedef std::unique_ptr<VideoDispatcher> Ptr;

        /// @param pipeline  Client-side video receiver pipeline (decode + present)
        explicit VideoDispatcher(VideoReceiverPipeline* pipeline);
        virtual ~VideoDispatcher() = default;

        VideoDispatcher(const VideoDispatcher&) = delete;
        VideoDispatcher& operator=(const VideoDispatcher&) = delete;

        // ── ClientTransport::VideoReceiverCallback ───────────────────────────

        /// Called when the server sends a codec init block.
        /// Forwards to pipeline->OnInputChanged.
        bool OnVideoInit(const char* codec,
                         transport_common::StreamID streamID,
                         int64_t initID,
                         const NSize& streamResolution,
                         const NRect& viewport,
                         uint32_t bitDepth,
                         bool stereoscopic,
                         bool foveated,
                         const void* initBlock,
                         size_t initBlockSize) override;

        /// Called when the server sends an encoded video frame.
        /// Extracts subframes and forwards each to pipeline->SubmitInput.
        void OnVideoFrame(transport_common::StreamID streamID,
                          const transport_common::ReceivableVideoFrame& frame) override;

        /// Called when the server sends statistics.
        /// Stores stats for later query.
        void OnVideoServerStats(transport_common::StreamID streamID,
                                void* stats) override;

    private:
        VideoReceiverPipeline*  m_Pipeline;
        void*                   m_LastServerStats   = nullptr;

        mutable std::recursive_mutex    m_Guard; // AMD: AMFCriticalSection (recursive)
    };

} // namespace nsdk::video

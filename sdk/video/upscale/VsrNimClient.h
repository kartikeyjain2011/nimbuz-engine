/*
 * NimbusStream SDK — VSR NIM Client
 *
 * Bidirectional-streaming gRPC client for NVIDIA's Video Super Resolution NIM
 * (nvcr.io/nim/nvidia/vsr-nim:1.0.10). Offloads AI upscaling to a VSR NIM
 * sidecar container: the SDK feeds compressed frames and receives upscaled
 * compressed frames.
 *
 * Protocol (documented): nvidia.video_processing.v1beta1
 *   VideoSuperResolutionService.ProcessVideo(stream StreamingVSRRequest)
 *                                    returns (stream StreamingVSRResponse)
 * First request carries VSRConfig; subsequent requests carry MediaBuffer.
 *
 * Build gating: the gRPC-dependent implementation is compiled only when
 * NSDK_ENABLE_VSR_NIM is defined (requires gRPC++, protobuf, and the generated
 * stubs from vsr.proto/common.proto). Without it, the class links as a no-op
 * that reports "not compiled in" — so the SDK builds with zero new deps by
 * default.
 *
 * ── Where this fits in cloud gaming (honest latency note) ──
 * VSR NIM decodes → upscales → re-encodes, which adds a transcode hop. It is
 * NOT on the twitch-latency capture→encode path. Recommended uses:
 *   • Optional "enhanced quality" mode for non-competitive titles: render/
 *     encode at 1080p on a cheaper GPU tier, upscale to 4K via VSR before the
 *     final egress encode.
 *   • Replay/VOD/clip enhancement.
 *   • Thin-client upgrade where the client GPU cannot upscale.
 * Use VsrQuality::LOW_LATENCY for interactive paths.
 *
 * Namespace: nsdk::video::upscale
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "VsrUpscaleTypes.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <thread>

namespace nsdk::video::upscale
{
    // ─────────────────────────────────────────────────────────────────────────
    // VsrNimClient — manages one ProcessVideo bidirectional stream.
    // ─────────────────────────────────────────────────────────────────────────
    class VsrNimClient
    {
    public:
        // Called on the reader thread with each upscaled compressed frame.
        //   data/size : Annex-B / OBU compressed bytes of the upscaled frame
        //   pts       : presentation timestamp echoed from the pipeline
        //   endOfStream: true on the final buffer
        using OnUpscaledFrame =
            std::function<void(const uint8_t* data, size_t size, uint64_t pts, bool endOfStream)>;

        // Called when the pipeline reports readiness, completion, or error.
        using OnStatus =
            std::function<void(int code, const std::string& message)>;

        VsrNimClient();
        ~VsrNimClient();

        VsrNimClient(const VsrNimClient&) = delete;
        VsrNimClient& operator=(const VsrNimClient&) = delete;

        // True when built with NSDK_ENABLE_VSR_NIM (gRPC available).
        static bool IsSupported() noexcept;

        void SetOnUpscaledFrame(OnUpscaledFrame cb) { m_onFrame = std::move(cb); }
        void SetOnStatus(OnStatus cb)               { m_onStatus = std::move(cb); }

        // Open the ProcessVideo stream and send the initial VSRConfig. Blocks up
        // to config.connectTimeoutMs for the channel to be ready. Returns false
        // on validation failure, connect timeout, or when not compiled in.
        bool Start(const VsrUpscaleConfig& config);

        // Send one compressed input frame (STREAM_TYPE_GRPC input path only).
        // Set endOfStream=true on the last frame to flush. Returns false if the
        // stream is not open or the write fails.
        bool SubmitFrame(const uint8_t* data, size_t size, uint64_t pts, bool endOfStream = false);

        // Signal end-of-input and close the writer half; the reader drains any
        // remaining upscaled frames until the server closes the stream.
        void Finish();

        // Tear down the stream and join the reader thread.
        void Stop();

        bool IsRunning() const noexcept { return m_running.load(); }

        // Counters (thread-safe).
        uint64_t FramesSubmitted() const noexcept { return m_framesSubmitted.load(); }
        uint64_t FramesReceived()  const noexcept { return m_framesReceived.load(); }

    private:
        void ReaderLoop();

        OnUpscaledFrame       m_onFrame;
        OnStatus              m_onStatus;

        std::atomic<bool>     m_running{false};
        std::atomic<uint64_t> m_framesSubmitted{0};
        std::atomic<uint64_t> m_framesReceived{0};

        std::thread           m_readerThread;

        // Opaque gRPC state (channel/stub/stream/context). Defined only in the
        // NSDK_ENABLE_VSR_NIM build; kept as a PIMPL so this header carries no
        // gRPC includes.
        struct Impl;
        std::unique_ptr<Impl> m_impl;
    };

} // namespace nsdk::video::upscale

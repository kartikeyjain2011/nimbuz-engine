/*
 * NimbusStream SDK — PC Video Receiver Pipeline
 *
 * AMD ref: sdk/video/VideoReceiverPipelinePC.h
 * AMD equivalent: ssdk::video::VideoReceiverPipelinePC
 * Namespace: nsdk::video
 *
 * PC-specific receiver pipeline: NVDEC decode → CUDA post-processing →
 * color space conversion → optional upscale → AV sync → present.
 *
 * AMD's pipeline chain: Decoder → Denoiser → HQScaler → VideoConverter → AVSync → Presenter
 * Our NVIDIA equivalent: Decoder → CUDA NV12→BGRA kernel → optional CUDA resize → present
 *
 * We don't have AMF's VideoConverter/HQScaler/VQEnhancer components, so we
 * implement the equivalent post-processing using CUDA kernels:
 *   - Color space conversion: NV12→BGRA via nppiNV12ToBGR (NPP) or custom CUDA kernel
 *   - Upscaling: CUDA bilinear/Lanczos resize (no FSR equivalent on NVIDIA — use DLSS or bilinear)
 *   - Denoising: skipped on Linux (AMD also skips on Linux), optional CUDA bilateral filter
 *   - Aspect ratio: letterbox padding in the conversion kernel
 *
 * GPU: NVIDIA (NVDEC + CUDA + D3D11/Vulkan interop)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "VideoReceiverPipeline.h"
#include "MonoscopicVideoInput.h"
#include "util/stats/ClientStatsManager.h"
#include "util/pipeline/AVSynchronizer.h"
#include "transports/transport-common/Transport.h"

#include <cuda.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <vector>

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // VideoReceiverPipelinePC — PC decode + post-process + present pipeline
    //
    // AMD equivalent: ssdk::video::VideoReceiverPipelinePC (466 lines)
    //   - Extends VideoReceiverPipeline
    //   - Creates MonoscopicVideoInput for NVDEC decode
    //   - Post-processing chain: Denoiser → Scaler → Converter → AVSync
    //   - Stats manager integration (decoder queue depth tracking)
    //   - Color range change detection and converter reinit
    //   - Aspect ratio correction with letterboxing
    //   - HDR tone mapping for 10-bit content
    //
    // Lifecycle:
    //   1. Construct with CUcontext
    //   2. Init(preserveAspectRatio, enableUpscale, enableDenoise)
    //   3. OnInputChanged() — creates/reinits decoder + post-processing
    //   4. SubmitInput() — forwards compressed data to decoder (with stats)
    //   5. OnVideoFrame() — post-process + present decoded frames
    //   6. Terminate()
    // ─────────────────────────────────────────────────────────────────────────

    class VideoReceiverPipelinePC
        : public VideoReceiverPipeline
        , public MonoscopicVideoInput::Consumer
    {
    public:
        typedef std::shared_ptr<VideoReceiverPipelinePC> Ptr;

        // Video presenter callback — platform-specific rendering
        // AMD: VideoPresenterPtr with SubmitInput(AMFSurface*), Flush(), GetFrameWidth/Height
        using FramePresentCallback = std::function<void(const uint8_t* bgraData, uint32_t width,
                                                         uint32_t height, uint32_t pitch, npts pts)>;

        /// @param ctx  CUDA context for NVDEC operations
        explicit VideoReceiverPipelinePC(CUcontext ctx);
        ~VideoReceiverPipelinePC() override;

        VideoReceiverPipelinePC(const VideoReceiverPipelinePC&) = delete;
        VideoReceiverPipelinePC& operator=(const VideoReceiverPipelinePC&) = delete;

        /// Initialize the PC receiver pipeline.
        /// AMD: Init(uvdInstance, preserveAspectRatio, hqUpscale, denoise)
        /// @param preserveAspectRatio  Whether to maintain aspect ratio during present
        /// @param enableUpscale        Enable CUDA upscaling when stream < display resolution
        /// @param enableDenoise        Enable CUDA denoising (bilateral filter)
        bool Init(bool preserveAspectRatio = true, bool enableUpscale = false, bool enableDenoise = false);

        /// Stop the decoder and release resources.
        /// AMD: Terminate() — nulls all members outside lock, then terminates
        void Terminate();

        /// Set stats manager for decoder queue depth tracking.
        /// AMD: SetStatsManager(ClientStatsManager::Ptr)
        void SetStatsManager(nsdk::util::ClientStatsManager::Ptr statsManager);

        /// Set AV synchronizer for frame timing.
        void SetAVSynchronizer(nsdk::util::AVSynchronizer::Ptr avSync);

        /// Set the presenter dimensions (for aspect ratio / upscale calculations).
        void SetPresenterSize(uint32_t width, uint32_t height);

        /// Set a callback for presenting decoded+converted frames.
        void SetPresentCallback(FramePresentCallback callback);

        // ── VideoReceiverPipeline overrides ──────────────────────────────────

        /// Called when codec/resolution changes. Creates or reinitializes
        /// the MonoscopicVideoInput decoder and post-processing chain.
        /// AMD: OnInputChanged — reinits decoder, terminates old pipeline,
        ///      rebuilds Denoiser→Scaler→Converter→AVSync chain
        bool OnInputChanged(
            const char* codec,
            transport_common::InitID initID,
            const NSize& resolution,
            const NRect& viewport,
            uint32_t bitDepth,
            bool stereoscopic,
            bool foveated,
            const void* initBlock,
            size_t initBlockSize) override;

        /// Forward compressed video data to MonoscopicVideoInput for decoding.
        /// AMD: SubmitInput — increments decoder queue depth via stats manager
        bool SubmitInput(
            const void* data,
            size_t size,
            transport_common::VideoFrame::SubframeType subframeType,
            bool discontinuity) override;

        // ── MonoscopicVideoInput::Consumer ───────────────────────────────────

        /// Receives decoded CUDA frames from the decoder.
        /// AMD: OnVideoFrame — decrements decoder queue depth, runs post-processing
        ///      pipeline (denoiser→scaler→converter), handles color range changes,
        ///      flushes pipeline on discontinuity, submits to AVSync→Presenter
        void OnVideoFrame(CUdeviceptr frame, uint32_t pitch, npts pts) override;

    private:
        /// Initialize CUDA color space converter (NV12→BGRA).
        /// AMD equivalent: InitConverter() — creates AMFVideoConverter component
        bool InitConverter();

        /// Initialize CUDA upscaler (bilinear resize).
        /// AMD equivalent: InitScaler() — creates AMFHQScaler with FSR
        bool InitScaler();

        /// Initialize CUDA denoiser (bilateral filter).
        /// AMD equivalent: InitDenoiser() — creates AMFVQEnhancer
        bool InitDenoiser();

        /// Run the CUDA NV12→BGRA conversion kernel.
        bool ConvertNV12ToBGRA(CUdeviceptr nv12Frame, uint32_t nv12Pitch,
                                uint32_t width, uint32_t height, bool is10Bit);

        /// Run the CUDA bilinear upscale kernel.
        bool UpscaleFrame(uint32_t srcWidth, uint32_t srcHeight,
                          uint32_t dstWidth, uint32_t dstHeight);

        /// Apply letterbox padding for aspect ratio preservation.
        void CalculateLetterbox(uint32_t srcW, uint32_t srcH,
                                uint32_t dstW, uint32_t dstH,
                                uint32_t& outX, uint32_t& outY,
                                uint32_t& outW, uint32_t& outH) const;

    private:
        MonoscopicVideoInput::Ptr               m_Input;
        CUcontext                               m_CudaCtx;
        bool                                    m_PreserveAspectRatio   = true;
        bool                                    m_EnableUpscale         = false;
        bool                                    m_EnableDenoise         = false;
        bool                                    m_PipelineInitialized   = false;

        // Post-processing state
        CUdeviceptr                             m_ConvertedFrame        = 0;     // BGRA output buffer (GPU)
        size_t                                  m_ConvertedFrameSize    = 0;
        uint32_t                                m_ConvertedPitch        = 0;

        CUdeviceptr                             m_ScaledFrame           = 0;     // Upscaled output buffer (GPU)
        size_t                                  m_ScaledFrameSize       = 0;
        uint32_t                                m_ScaledPitch           = 0;

        // Presenter dimensions (for upscale target)
        uint32_t                                m_PresenterWidth        = 0;
        uint32_t                                m_PresenterHeight       = 0;

        // Host staging buffer for CPU-accessible present path
        std::vector<uint8_t>                    m_StagingBuffer;

        // Frame metadata
        npts                                    m_LastFramePts          = 0;
        uint32_t                                m_LastFrameWidth        = 0;
        uint32_t                                m_LastFrameHeight       = 0;
        uint32_t                                m_LastFramePitch        = 0;
        std::atomic<bool>                       m_FrameReady{false};

        // First frame tracking (AMD: m_FirstVideoFrame for PTS calibration)
        bool                                    m_FirstVideoFrame       = true;
        npts                                    m_FirstVideoPts         = 0;

        // Stats manager (AMD: IncrementDecoderQueueDepth on submit, Decrement on frame)
        nsdk::util::ClientStatsManager::Ptr     m_StatsManager;

        // AV synchronizer (AMD: passes frames through AVSync before presenter)
        nsdk::util::AVSynchronizer::Ptr         m_AVSynchronizer;

        // Presenter callback
        FramePresentCallback                    m_PresentCallback;
    };

} // namespace nsdk::video

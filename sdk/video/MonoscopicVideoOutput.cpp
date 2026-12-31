// SPDX-License-Identifier: GPL-3.0-only
// Parts of this file come from Sunshine (https://github.com/LizardByte/Sunshine),
// Copyright (c) LizardByte and the Sunshine contributors, GPL-3.0-only.
// Changed for the Nimbuz streaming engine by NimbusPlay, 2025-2026.
// This notice goes before any other licence note in this file.

/*
 * NimbusStream SDK — Monoscopic Video Output (Implementation)
 *
 * AMD ref: sdk/video/MonoscopicVideoOutput.cpp
 * AMD equivalent: ssdk::video::MonoscopicVideoOutput
 * Namespace: nsdk::video
 *
 * NVIDIA THREADING FIX:
 *   AMD's AMF encoder is COM-based and thread-safe, so AMD inits on the
 *   main thread and encodes on the capture thread. NVIDIA's NVENC requires
 *   ALL API calls on the SAME thread with the CUDA context current.
 *
 *   Per the NvFBCToGLEnc.c reference sample, capture + encode + lock + write
 *   all happen in one loop on one thread. This implementation follows that
 *   pattern:
 *
 *   - Init() stores config only (main thread, no NVENC calls)
 *   - First SubmitCapturedFrame() initializes NVENC (capture thread)
 *   - Every SubmitCapturedFrame() does: encode → lock → send (capture thread)
 *   - No separate poll thread — all inline on the capture thread
 *
 * GPU: NVIDIA (NvFBC + NVENC + CUDA)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "MonoscopicVideoOutput.h"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>

namespace nsdk::video
{
    using namespace transport_common;

    MonoscopicVideoOutput::MonoscopicVideoOutput(
        VideoTransmitterAdapter& adapter,
        VideoEncodeEngine::Ptr encoder,
        NvFBCCapture* capture)
        : m_Adapter(adapter)
        , m_Encoder(std::move(encoder))
        , m_Capture(capture)
    {
    }

    MonoscopicVideoOutput::~MonoscopicVideoOutput()
    {
        Terminate();
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Init — store config, mark init pending (main thread, NO NVENC calls)
    //
    // AMD calls m_Encoder->Init() here on the main thread. We CANNOT do that
    // because NVENC requires all API calls on the same thread with the CUDA
    // context current. The capture thread will call InitEncoderOnCaptureThread()
    // on the first SubmitCapturedFrame().
    // ─────────────────────────────────────────────────────────────────────────

    bool MonoscopicVideoOutput::Init(const EncoderConfig& config)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_Configured)
        {
            return false;
        }

        if (m_Encoder == nullptr)
        {
            return false;
        }

        m_Config = config;

        // ── Issue #2: reusable output buffers (default OFF) ──────────────────
        // Enabled via EncoderConfig.reuseOutputBuffers OR env NIMBUS_PREALLOC_BITSTREAM=1.
        // When off, RetrieveAndSendEncodedFrame() uses the original per-frame
        // allocation path byte-for-byte.
        m_ReuseOutputBuffers = config.reuseOutputBuffers;
        if (const char* env = std::getenv("NIMBUS_PREALLOC_BITSTREAM"))
        {
            if (env[0] == '1')
                m_ReuseOutputBuffers = true;
        }
        if (m_ReuseOutputBuffers)
        {
            std::cerr << "[MonoscopicVideoOutput] Reusable output buffers ENABLED "
                         "(per-frame bitstream/NBuffer recycling)\n";
        }

        // Mark that we have a valid config and are waiting for the capture
        // thread to perform the actual NVENC initialization.
        m_EncoderInitPending.store(true);
        m_EncoderReady.store(false);
        m_SequenceNumber.store(0);
        m_OutputThreadStop.store(false);
        m_OutputThreadRunning.store(false);
        m_Configured = true;

        std::cerr << "[MonoscopicVideoOutput] Config stored, NVENC init deferred to capture thread\n";
        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // InitEncoderOnCaptureThread — actual NVENC initialization
    //
    // Called from SubmitCapturedFrame() on the capture thread where the CUDA
    // context is current. This is the NVIDIA-correct location for:
    //   - NvEncOpenEncodeSessionEx
    //   - NvEncInitializeEncoder
    //   - NvEncCreateBitstreamBuffer
    //   - NvEncGetSequenceParams
    //
    // After init, sends the video init block (SPS/PPS) to all connected
    // clients and signals WaitForEncoderReady().
    // ─────────────────────────────────────────────────────────────────────────

    bool MonoscopicVideoOutput::InitEncoderOnCaptureThread()
    {
        std::cerr << "[MonoscopicVideoOutput] Initializing NVENC on capture thread...\n";

        // Initialize the NVENC encoder — CUDA context is current on this thread
        if (!m_Encoder->Init(m_Config))
        {
            std::cerr << "[MonoscopicVideoOutput] NVENC Init FAILED on capture thread\n";
            // Init can fail after opening an NVENC session or allocating a
            // subset of resources. Tear it down before the bounded retry so a
            // retry never operates on partially initialized state.
            m_Encoder->Terminate();
            return false;
        }

        // Extract sequence header (SPS/PPS for H.264/HEVC, SeqHdr for AV1)
        // via NvEncGetSequenceParams. This is sent as the init block to
        // clients so they can configure their decoders.
        if (!m_Encoder->GetExtraData(m_ExtraData))
        {
            std::cerr << "[MonoscopicVideoOutput] GetExtraData FAILED\n";
            m_Encoder->Terminate();
            return false;
        }

        // Increment init ID for this new encoder configuration
        ++m_InitID;
        m_FrameBudget.Reset();

        // Send init block to all connected clients via the adapter
        const NSize resolution = { static_cast<int32_t>(m_Config.width),
                                   static_cast<int32_t>(m_Config.height) };
        // GAP 12: Use CalculateViewport() for aspect ratio preservation
        // instead of hardcoded full-frame viewport.
        const NRect viewport = CalculateViewport();

        auto result = m_Adapter.SendVideoInit(
            m_Config.codec,
            m_InitID,
            resolution,
            viewport,
            m_Config.bitDepth,
            false,  // stereoscopic
            false,  // foveated
            m_ExtraData.data(),
            m_ExtraData.size());

        // SendVideoInit caches the init block for late-joining sessions.
        // It returns FAIL if no sessions are registered yet — that's OK,
        // the init block will be sent when the first session subscribes
        // via VideoTransmitterAdapter::SendInitToSession().
        (void)result; // non-fatal: no sessions yet is expected at init time

        // On Windows, NVENC async mode follows NVIDIA's documented two-thread
        // model: the capture thread submits and this output worker waits on the
        // per-bitstream completion events before locking/sending packets.
        if (m_Encoder->IsAsyncMode())
        {
            StartOutputThread();
        }

        // Signal that the encoder is ready
        m_EncoderReady.store(true);
        {
            std::lock_guard<std::mutex> lk(m_ReadyMutex);
            m_ReadyCV.notify_all();
        }

        std::cerr << "[MonoscopicVideoOutput] NVENC initialized on capture thread: "
                  << m_Config.width << "x" << m_Config.height << "\n";
        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // ResizeOnCaptureThread — rebuild NVENC at a new size (live resolution switch)
    //
    // The input ring is allocated and registered at the init size and
    // NvEncReconfigureEncoder can only shrink below maxEncodeWidth/Height, so a
    // switch is a full re-init: InitEncoderOnCaptureThread sends the new SPS/PPS
    // under a new InitID, and the forced IDR follows it.
    // ─────────────────────────────────────────────────────────────────────────

    bool MonoscopicVideoOutput::ResizeOnCaptureThread(uint32_t width, uint32_t height)
    {
        if (m_Encoder == nullptr || !m_Configured || width == 0 || height == 0)
        {
            return false;
        }
        if (width == m_Config.width && height == m_Config.height)
        {
            return true;
        }

        EncoderConfig next = m_Config;
        next.width = width;
        next.height = height;
        next.maxWidth = width;
        next.maxHeight = height;
        return RebuildOnCaptureThread(m_Encoder, next);
    }

    bool MonoscopicVideoOutput::SwitchEncoderOnCaptureThread(
        VideoEncodeEngine::Ptr encoder, PixelFormat inputFormat, HDRType hdrType, uint32_t bitDepth)
    {
        if (encoder == nullptr || m_Encoder == nullptr || !m_Configured)
        {
            return false;
        }
        EncoderConfig next = m_Config;
        next.codec = encoder->GetCodecName();
        next.inputFormat = inputFormat;
        next.hdrType = hdrType;
        next.bitDepth = bitDepth;
        return RebuildOnCaptureThread(std::move(encoder), next);
    }

    bool MonoscopicVideoOutput::RebuildOnCaptureThread(
        VideoEncodeEngine::Ptr encoder, const EncoderConfig& config)
    {
        const EncoderConfig previous = m_Config;
        const VideoEncodeEngine::Ptr previousEncoder = m_Encoder;
        const auto rebuild = [this](const VideoEncodeEngine::Ptr& nextEncoder, const EncoderConfig& nextConfig) {
            StopOutputThread();
            if (m_EncoderReady.load())
            {
                m_Encoder->Terminate();   // sends EOS and drains
            }
            m_EncoderReady.store(false);
            m_Encoder = nextEncoder;
            m_Config = nextConfig;
            return InitEncoderOnCaptureThread();
        };

        const bool rebuilt = rebuild(encoder, config);
        if (rebuilt) m_EncoderInitPending.store(false);
        if (!rebuilt)
        {
            std::cerr << "[MonoscopicVideoOutput] NVENC re-init (" << config.codec << " " << config.width << "x"
                      << config.height << ") failed; restoring " << previous.codec << " " << previous.width << "x"
                      << previous.height << "\n";
            if (!rebuild(previousEncoder, previous))
            {
                // Leave the deferred-init retry path to recover on the next frame.
                m_InitRetryCount = 0;
                m_EncoderInitPending.store(true);
            }
        }
        m_ForceKeyFrame.store(true);
        return rebuilt;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Terminate — flush and destroy encoder
    //
    // Must be called after the capture thread has stopped, or from the
    // capture thread itself. This ensures NVENC cleanup happens on the
    // same thread that initialized it (or after that thread is gone).
    // ─────────────────────────────────────────────────────────────────────────

    void MonoscopicVideoOutput::Terminate()
    {
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);

            if (!m_Configured)
            {
                return;
            }

            m_Configured = false;
        }

        // The output worker can be blocked on a completion event. Stop and join
        // it before flushing/destroying its NVENC buffers.
        StopOutputThread();

        // Flush and terminate the encoder (if it was ever initialized)
        if (m_Encoder != nullptr && m_EncoderReady.load())
        {
            m_Encoder->Terminate();   // sends EOS and drains
        }

        m_EncoderReady.store(false);
        m_EncoderInitPending.store(false);
        m_ExtraData.clear();

        // Wake any waiters
        {
            std::lock_guard<std::mutex> lk(m_ReadyMutex);
            m_ReadyCV.notify_all();
        }
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Windows NVENC async output worker
    //
    // NVIDIA's Programming Guide requires a second thread to wait on each
    // output-buffer completion event and then lock the bitstream. Linux never
    // enters this path because VideoEncodeEngine disables async there.
    // ─────────────────────────────────────────────────────────────────────────

    void MonoscopicVideoOutput::StartOutputThread()
    {
        if (m_OutputThread.joinable() || m_Encoder == nullptr ||
            !m_Encoder->IsAsyncMode())
        {
            return;
        }

        m_OutputThreadStop.store(false, std::memory_order_release);
        m_OutputThread = std::thread(&MonoscopicVideoOutput::OutputThreadFunc, this);
    }

    void MonoscopicVideoOutput::StopOutputThread()
    {
        m_OutputThreadStop.store(true, std::memory_order_release);
        m_OutputWakeCV.notify_all();
        if (m_OutputThread.joinable())
        {
            m_OutputThread.join();
        }
        m_OutputThreadRunning.store(false, std::memory_order_release);
    }

    void MonoscopicVideoOutput::OutputThreadFunc()
    {
        m_OutputThreadRunning.store(true, std::memory_order_release);
        std::cerr << "[MonoscopicVideoOutput] Windows NVENC async output worker started\n";

        while (!m_OutputThreadStop.load(std::memory_order_acquire))
        {
            {
                std::unique_lock<std::mutex> wakeLock(m_OutputWakeMutex);
                m_OutputWakeCV.wait_for(wakeLock, std::chrono::milliseconds(25), [this]() {
                    return m_OutputThreadStop.load(std::memory_order_acquire) ||
                        (m_Encoder != nullptr && m_Encoder->GetPendingFrameCount() > 0);
                });
            }

            // Drain in strict submission order. GetEncodedFrame waits for the
            // current ring slot's completion event (up to 100 ms), then releases
            // the corresponding input mapping before capture can reuse that slot.
            while (!m_OutputThreadStop.load(std::memory_order_acquire) &&
                   m_Encoder != nullptr && m_Encoder->GetPendingFrameCount() > 0)
            {
                const bool sent = RetrieveAndSendEncodedFrame();
                if (!sent)
                {
                    // A completion event can time out while the hardware is
                    // still working. Avoid a busy loop; the next wait/poll
                    // checks it again without blocking the capture thread.
                    break;
                }
            }
        }

        std::cerr << "[MonoscopicVideoOutput] Windows NVENC async output worker stopped\n";
        m_OutputThreadRunning.store(false, std::memory_order_release);
    }

    // ─────────────────────────────────────────────────────────────────────────
    // SubmitCapturedFrame — the core encode path (capture thread only)
    //
    // NVIDIA single-thread pattern (per NvFBCToGLEnc.c):
    //   1. On first call: initialize NVENC (deferred from Init())
    //   2. Submit CUDA surface to NVENC (NvEncEncodePicture)
    //   3. Lock bitstream output (NvEncLockBitstream) — synchronous on Linux
    //   4. Wrap in TransmittableVideoFrame and send via adapter
    //   5. Unlock bitstream (NvEncUnlockBitstream)
    //
    // All steps happen on the capture thread with CUDA context current.
    // No separate poll thread — this is the key architectural difference
    // from the AMD pattern where a separate thread polls AMFComponent output.
    // ─────────────────────────────────────────────────────────────────────────

    bool MonoscopicVideoOutput::SubmitCapturedFrame(
        CUdeviceptr input,
        uint32_t pitch,
        npts originPts)
    {
        if (m_Encoder == nullptr || !m_Configured)
        {
            return false;
        }

        // ── Deferred NVENC init on first frame ──────────────────────────────
        // The CUDA context is current on this thread (capture thread pushed it).
        // This is the NVIDIA-correct place to open the NVENC session.
        if (m_EncoderInitPending.load())
        {
            // Retry init 100ms apart at first, then every 2s for as long as it
            // fails. NVENC can fail transiently if the GPU is still warming up or
            // if another process holds the encoder session limit; giving up would
            // leave the stream black until the process restarts.
            if (!m_EncoderReady.load())
            {
                const auto initNow = std::chrono::steady_clock::now();
                if (initNow < m_NextInitAttempt)
                {
                    return false;
                }

                if (!InitEncoderOnCaptureThread())
                {
                    ++m_InitRetryCount;
                    m_NextInitAttempt = std::chrono::steady_clock::now() +
                        std::chrono::milliseconds(m_InitRetryCount < 3 ? 100 : 2000);
                    std::cerr << "[MonoscopicVideoOutput] NVENC init attempt "
                              << m_InitRetryCount << " failed, will retry\n";
                    // Don't clear m_EncoderInitPending — a later frame retries
                    return false;
                }
                m_InitRetryCount = 0;
                m_EncoderInitPending.store(false);
            }
        }

        if (!m_EncoderReady.load())
        {
            return false;
        }

        // ABR/GCC callbacks run on WebRTC threads, while NVENC configuration
        // and submission belong to this capture thread. Apply a coalesced
        // bitrate request preferentially when the async output ring is empty,
        // so a reconfigure does not race a lock/unmap of an in-flight
        // bitstream.
        //
        // The wait is BOUNDED. Waiting unconditionally for an empty ring was a
        // deadlock in the control loop: under sustained overload the ring never
        // drains, so the one mechanism that could relieve the overload was
        // permanently suppressed, and the encoder kept producing above the path
        // capacity until the post-payloader queue reached its byte bound.
        //
        // Forcing the reconfigure after a bounded number of deferrals is safe
        // per the NVENC Programming Guide's reconfigure contract: a bitrate
        // change through NvEncReconfigureEncoder does not require
        // forceIDR/resetEncoder (mirrored by the NVIDIA AppEncLowLatency
        // sample), and this still executes on the capture thread that owns the
        // NVENC session, not on the GCC callback thread.
        const uint32_t requestedBitrate =
            (std::chrono::steady_clock::now() < m_NextBitrateTry)
                ? 0
                : m_PendingBitrate.exchange(0, std::memory_order_acq_rel);
        if (requestedBitrate != 0)
        {
            // ~1 second of frames at 60 fps.
            constexpr uint32_t kMaxBitrateDeferrals = 60;
            const bool ringDrained = (m_Encoder->GetPendingFrameCount() == 0);
            const bool forceApply  = (m_BitrateDeferrals >= kMaxBitrateDeferrals);

            if (forceApply && !ringDrained)
            {
                std::cerr << "[MonoscopicVideoOutput] Applying ABR bitrate "
                          << requestedBitrate << " bps with " << m_Encoder->GetPendingFrameCount()
                          << " frame(s) still in the async ring after "
                          << m_BitrateDeferrals
                          << " deferrals -- the ring is not draining under load\n";
            }

            if (ringDrained || forceApply)
            {
                m_BitrateDeferrals = 0;
                if (m_Encoder->UpdateBitrate(requestedBitrate))
                {
                    // The encoder may have to stay below the request (HDR10).
                    m_Config.averageBitRate = m_Config.maxBitRate = m_Encoder->GetBitrate();
                    std::cerr << "[MonoscopicVideoOutput] Applied queued ABR bitrate "
                              << m_Config.averageBitRate << " bps on capture thread\n";
                }
                else
                {
                    std::cerr << "[MonoscopicVideoOutput] Failed queued ABR bitrate "
                              << requestedBitrate << " bps; retrying in 1 s\n";
                    m_NextBitrateTry = std::chrono::steady_clock::now() + std::chrono::seconds(1);
                    uint32_t noNewerRequest = 0;
                    (void)m_PendingBitrate.compare_exchange_strong(
                        noNewerRequest, requestedBitrate, std::memory_order_release);
                }
            }
            else
            {
                // Preserve the newest request until the completion ring is
                // drained. Do not block capture or mutate NVENC mid-frame.
                ++m_BitrateDeferrals;
                uint32_t noNewerRequest = 0;
                (void)m_PendingBitrate.compare_exchange_strong(
                    noNewerRequest, requestedBitrate, std::memory_order_release);
            }
        }

        // Player-selected frame rate. UpdateFramerate re-derives the one-frame
        // VBV (bitrate / fps), so CBR keeps budgeting bits per frame correctly.
        const uint32_t requestedFramerate =
            m_PendingFramerate.exchange(0, std::memory_order_acq_rel);
        if (requestedFramerate != 0 &&
            !(requestedFramerate == m_Config.frameRateNum && m_Config.frameRateDen == 1))
        {
            constexpr uint32_t kMaxFramerateDeferrals = 60;
            const bool ringDrained = (m_Encoder->GetPendingFrameCount() == 0);
            if (ringDrained || m_FramerateDeferrals >= kMaxFramerateDeferrals)
            {
                m_FramerateDeferrals = 0;
                if (m_Encoder->UpdateFramerate(requestedFramerate, 1))
                {
                    m_Config.frameRateNum = requestedFramerate;
                    m_Config.frameRateDen = 1;
                    std::cerr << "[MonoscopicVideoOutput] Applied frame rate "
                              << requestedFramerate << " fps on capture thread\n";
                }
                else
                {
                    std::cerr << "[MonoscopicVideoOutput] NVENC rejected frame rate "
                              << requestedFramerate << " fps; keeping "
                              << m_Config.frameRateNum << " fps\n";
                }
            }
            else
            {
                ++m_FramerateDeferrals;
                uint32_t noNewerRequest = 0;
                (void)m_PendingFramerate.compare_exchange_strong(
                    noNewerRequest, requestedFramerate, std::memory_order_release);
            }
        }

        // ── GAP 12: Track input resolution for CalculateViewport ─────────────
        // AMD: UpdateInputResolutionIfChanged() tracks capture resolution.
        // NvFBC capture resolution may differ from encode resolution (e.g.,
        // 2560x1440 capture → 1920x1080 encode). CalculateViewport() uses
        // this to compute letterbox/pillarbox coordinates.
        // We derive input resolution from the NvFBC capture via m_Capture.
        if (m_Capture != nullptr)
        {
            int32_t capW = static_cast<int32_t>(m_Capture->GetWidth());
            int32_t capH = static_cast<int32_t>(m_Capture->GetHeight());
            if (capW > 0 && capH > 0)
            {
                m_InputResolution = { capW, capH };
            }
        }

        // ── FPS measurement (Sunshine 1:1: measure only, DO NOT reconfigure) ─
        // Sunshine keeps the NVENC encoder at a FIXED configured framerate and
        // paces capture to it (display_base.cpp + video.cpp); it never reconfigures
        // the encoder framerate to chase the measured capture rate. AMD's SDK did
        // chase it, but combined with our sleep-to-deadline pacer that causes an
        // oscillation: during startup/jitter the measured fps is briefly low, the
        // encoder gets reconfigured to e.g. 30/45/52, each NvEncReconfigureEncoder
        // re-seeds CBR/VBV (bitrate target = bitrate/fps) and hitches, and the
        // target keeps hunting instead of locking to 60. NVENC PG: reconfigure is
        // for bitrate/resolution, not for tracking source cadence. So we MEASURE
        // for diagnostics only and leave frameRateNum/Den fixed — stable 60.
        {
            auto now = std::chrono::steady_clock::now();
            if (m_FpsMeasureCount == 0)
            {
                m_FpsMeasureStart = now;
            }
            ++m_FpsMeasureCount;
            constexpr int64_t FPS_MEASUREMENT_PERIOD_US = 3000000; // 3 seconds
            auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(now - m_FpsMeasureStart).count();
            if (elapsed > FPS_MEASUREMENT_PERIOD_US)
            {
                // measurement available for logging/QoS stats; encoder framerate
                // stays fixed at the configured value (no UpdateFramerate here).
                m_FpsMeasureCount = 0;
            }
        }

        // A requested key frame is never skipped: the player is waiting for it.
        const auto budgetNow = std::chrono::steady_clock::now();
        const bool overBudget = m_FrameBudget.ShouldSkip(
            m_Config.averageBitRate,
            std::chrono::duration_cast<std::chrono::microseconds>(budgetNow.time_since_epoch()).count());
        if (overBudget && !m_ForceKeyFrame.load())
        {
            ++m_BudgetSkips;
            if (budgetNow >= m_NextBudgetLog)
            {
                m_NextBudgetLog = budgetNow + std::chrono::seconds(5);
                std::cerr << "[MonoscopicVideoOutput] Picture does not fit "
                          << m_Config.averageBitRate << " bps; skipping frames to hold the target ("
                          << m_BudgetSkips << " skipped in total)\n";
            }
            return true;
        }

        // ── Submit frame to NVENC ───────────────────────────────────────────
        uint32_t flags = 0;

        // AMD 1:1: MonoscopicVideoOutput::SubmitInput() checks ForceKeyFrame flag
        // and sets NV_ENC_PIC_FLAG_FORCEIDR. This is ONLY for:
        //   - Session boundaries (OnReadyToReceiveVideo → new client needs IDR)
        //   - Resolution changes (NvEncReconfigureEncoder with forceIDR)
        // This is NOT for error recovery. Per NVIDIA NVENC PG v13.0 §8.13:
        //   Error recovery uses Intra Refresh (automatic) + NvEncInvalidateRefFrames.
        //   PLI/FIR from WebRTC is NOT converted to ForceIDR.
        if (m_ForceKeyFrame.exchange(false))
        {
            // Sunshine 1:1 (.sunshine-ref/src/nvenc/nvenc_base.cpp:567):
            //   pic_params.encodePicFlags = force_idr ? NV_ENC_PIC_FLAG_FORCEIDR : 0;
            // The forced-IDR path sets ONLY NV_ENC_PIC_FLAG_FORCEIDR. Sunshine does
            // NOT set NV_ENC_PIC_FLAG_OUTPUT_SPSPPS per frame — SPS/PPS are attached
            // to EVERY IDR at the encoder-config level via repeatSPSPPS = 1
            // (nvenc_base.cpp:279). Our encoders already mirror this exactly:
            // NvencH264Encoder.cpp:85 and NvencHEVCEncoder.cpp:82 both set
            // repeatSPSPPS = 1, so a newly joined / reconnecting WebRTC decoder
            // receives SPS/PPS together with this forced IDR automatically. A
            // per-frame OUTPUT_SPSPPS is therefore redundant and is NOT a Sunshine
            // pattern, so it is not applied here. (This flag is ONLY for session
            // boundaries / resolution changes — never error recovery; PLI/FIR is
            // not converted to ForceIDR per NVENC PG v13.0 §8.13.)
            flags |= NV_ENC_PIC_FLAG_FORCEIDR;
            std::cerr << "[MonoscopicVideoOutput] ForceKeyFrame — IDR (session boundary; SPS/PPS via repeatSPSPPS)\n";
        }

        // Submit the CUDA surface to NVENC for encoding.
        // The encoder registers the CUdeviceptr as an external resource
        // for zero-copy encode (no PCIe transfer).
        // Phase-0 instrumentation: time the NVENC submit (encode) stage.
        auto tSubmit0 = std::chrono::steady_clock::now();
        bool submitOk = m_Encoder->SubmitFrame(input, pitch, originPts, flags);
        auto tSubmit1 = std::chrono::steady_clock::now();
        {
            static std::atomic<uint64_t> s_subTick{0};
            uint64_t st = s_subTick.fetch_add(1);
            if (st < 12 || (st % 300 == 0))
                std::cerr << "[MonoscopicVideoOutput] encode tick=" << st
                          << " SubmitFrame=" << (submitOk ? 1 : 0) << "\n";
        }
        if (!submitOk)
        {
            // Infinite GOP: a lost forced IDR is not replaced until the next PLI.
            if (flags & NV_ENC_PIC_FLAG_FORCEIDR) m_ForceKeyFrame.store(true);
            return false;
        }

        if (m_Encoder->IsAsyncMode())
        {
            // Windows: NvEncEncodePicture returned after queueing work. The
            // completion worker owns WaitForSingleObject + NvEncLockBitstream,
            // allowing this CUDA/NvFBC capture thread to fetch the next frame.
            m_OutputWakeCV.notify_one();
            return true;
        }

        // Linux synchronous path: NvEncLockBitstream blocks until encode is
        // complete. NVIDIA documents that async completion events are not
        // supported on Linux, so this remains inline there.
        auto tRetr0 = std::chrono::steady_clock::now();
        bool sent = RetrieveAndSendEncodedFrame();
        auto tRetr1 = std::chrono::steady_clock::now();

        // ── Phase-0 per-stage latency meter (additive; logs every 2s) ───────
        // Splits the on-thread cost into the NVENC submit (encode) stage and
        // the retrieve (NvEncLockBitstream) + packetize/send stage. This is the
        // measurement baseline for the streaming-engine optimization work — it
        // proves where the per-frame time actually goes before any change.
        {
            int64_t encodeUs = std::chrono::duration_cast<std::chrono::microseconds>(tSubmit1 - tSubmit0).count();
            int64_t retrSendUs = std::chrono::duration_cast<std::chrono::microseconds>(tRetr1 - tRetr0).count();
            static std::mutex s_stageMtx;
            static auto s_winStart = std::chrono::steady_clock::now();
            static int64_t s_encodeUs = 0;
            static int64_t s_retrSendUs = 0;
            static uint32_t s_frames = 0;
            std::lock_guard<std::mutex> slk(s_stageMtx);
            s_encodeUs += encodeUs;
            s_retrSendUs += retrSendUs;
            ++s_frames;
            double elapsed = std::chrono::duration<double>(tRetr1 - s_winStart).count();
            if (elapsed >= 2.0 && s_frames > 0)
            {
                std::fprintf(stderr,
                    "[MonoscopicVideoOutput] STAGE avg/frame: encodeSubmit=%.0fus "
                    "retrieve+send=%.0fus (%u frames in %.1fs)\n",
                    static_cast<double>(s_encodeUs) / s_frames,
                    static_cast<double>(s_retrSendUs) / s_frames,
                    s_frames, elapsed);
                s_winStart = tRetr1;
                s_encodeUs = 0;
                s_retrSendUs = 0;
                s_frames = 0;
            }
        }
        return sent;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // RetrieveAndSendEncodedFrame — lock bitstream, wrap, send
    //
    // Replaces the old PollEncoderOutput() thread. Called inline from
    // SubmitCapturedFrame() on the capture thread.
    // ─────────────────────────────────────────────────────────────────────────

    bool MonoscopicVideoOutput::RetrieveAndSendEncodedFrame()
    {
        npts pts = 0;
        VideoFrame::SubframeType frameType = VideoFrame::SubframeType::UNKNOWN;

        // ── Issue #2: pick the destination bitstream buffer ──────────────────
        // Reuse mode: fill a persistent vector whose heap capacity is retained
        // across frames (no per-frame allocation; only grows when a larger frame
        // — typically an IDR — arrives). Otherwise: a function-local vector,
        // byte-identical to the original path.
        std::vector<uint8_t> localBitstream;
        std::vector<uint8_t>* bsPtr;
        if (m_ReuseOutputBuffers)
        {
            if (!m_ReuseBitstream)
                m_ReuseBitstream = std::make_shared<std::vector<uint8_t>>();
            bsPtr = m_ReuseBitstream.get();
        }
        else
        {
            bsPtr = &localBitstream;
        }

        // Timed separately from the send below. The combined "retrieve+send"
        // figure cannot distinguish a blocking NvEncLockBitstream (encode still
        // in flight) from a slow push into webrtcbin, and those need opposite
        // fixes, so each stage is measured on its own.
        auto tLock0 = std::chrono::steady_clock::now();
        bool gotEncoded = m_Encoder->GetEncodedFrame(*bsPtr, pts, frameType);
        auto tLock1 = std::chrono::steady_clock::now();
        const auto lockUs = std::chrono::duration_cast<std::chrono::microseconds>(
            tLock1 - tLock0).count();
        {
            static std::atomic<uint64_t> s_retTick{0};
            uint64_t rt = s_retTick.fetch_add(1);
            if (rt < 12 || (rt % 300 == 0))
                std::cerr << "[MonoscopicVideoOutput] retrieve tick=" << rt
                          << " GetEncodedFrame=" << (gotEncoded ? 1 : 0)
                          << " size=" << bsPtr->size()
                          << " lockUs=" << lockUs << "\n";
        }
        if (!gotEncoded)
        {
            // Encode may still be in-flight for async mode (Windows).
            // On Linux synchronous mode this shouldn't happen after a
            // successful SubmitFrame, but handle gracefully.
            return false;
        }

        if (bsPtr->empty())
        {
            return false;
        }

        // ── Passive recording tee (diagnostics / capture self-test) ──────────
        // The bitstream is already host-resident here (post NvEncLockBitstream),
        // so appending it to a file adds NO extra copy on the GPU capture/encode
        // path — it is a straight write of the bytes we already have. Writes the
        // raw Annex-B elementary stream (SPS/PPS are embedded per-IDR by NVENC
        // with OUTPUT_SPSPPS / repeatSPSPPS), which ffmpeg/VLC can mux/play.
        if (m_Recording.load(std::memory_order_relaxed))
        {
            std::lock_guard<std::recursive_mutex> lk(m_Guard);
            if (m_RecordFile.is_open())
            {
                m_RecordFile.write(reinterpret_cast<const char*>(bsPtr->data()),
                                   static_cast<std::streamsize>(bsPtr->size()));
                m_RecordedBytes.fetch_add(bsPtr->size(), std::memory_order_relaxed);
                m_RecordedFrames.fetch_add(1, std::memory_order_relaxed);
            }
        }

        m_FrameBudget.OnEncoded(bsPtr->size());

        // Assign sequence numbers only as packets leave the output ring. The
        // async capture thread can be several frames ahead of completion, so
        // assigning at submit time would leave gaps or associate a future
        // sequence number with an earlier completed bitstream.
        const int64_t seqNum = m_SequenceNumber.fetch_add(1, std::memory_order_relaxed);
        bool isIDR = (frameType == VideoFrame::SubframeType::IDR ||
                      frameType == VideoFrame::SubframeType::I);
        TransmittableVideoFrame frame(
            VideoFrame::ViewType::MONOSCOPIC,
            pts,
            seqNum,
            isIDR); // discontinuity = true for IDR frames (WebRTC needs this for PLI recovery)

        // ── Wrap the encoded data in an NBuffer ──────────────────────────────
        // Reuse mode: recycle the persistent shared bitstream + NBuffer (no
        // make_shared per frame). Otherwise: move the local vector into a fresh
        // shared_ptr<vector> + NBuffer (original behavior). Both are safe because
        // the WebRTC session copies the NALUs into its own GstBuffer synchronously
        // inside SendVideoFrame, so nothing downstream retains our buffer after
        // the SendVideoFrame call below returns.
        std::shared_ptr<std::vector<uint8_t>> bufData;
        NBufferPtr nbuf;
        if (m_ReuseOutputBuffers)
        {
            bufData = m_ReuseBitstream;
            if (!m_ReuseNBuffer)
            {
                m_ReuseNBuffer = std::make_shared<NBuffer>(bufData, pts, -1);
            }
            else
            {
                m_ReuseNBuffer->data     = bufData;
                m_ReuseNBuffer->pts      = pts;
                m_ReuseNBuffer->duration = -1;
            }
            nbuf = m_ReuseNBuffer;
        }
        else
        {
            bufData = std::make_shared<std::vector<uint8_t>>(std::move(localBitstream));
            nbuf = std::make_shared<NBuffer>(bufData, pts, -1);
        }

        if (!frame.AddSubframe(frameType, nbuf))
        {
            return false;
        }

        // ── OBJECTIVE METER: measured FPS + measured bitrate (no estimates) ──
        // Accumulates the ACTUAL encoded byte sizes and frame count over a 2s
        // wall-clock window and logs the real fps and Mbps. This is hard proof of
        // stability — it reflects exactly what NVENC produced, independent of any
        // target/config value.
        {
            static std::mutex s_meterMtx;
            static auto s_winStart = std::chrono::steady_clock::now();
            static uint64_t s_bytes = 0;
            static uint32_t s_frames = 0;
            std::lock_guard<std::mutex> mlk(s_meterMtx);
            s_bytes += bufData->size();
            s_frames += 1;
            auto nowm = std::chrono::steady_clock::now();
            double elapsed = std::chrono::duration<double>(nowm - s_winStart).count();
            if (elapsed >= 2.0)
            {
                double fps  = s_frames / elapsed;
                double mbps = (s_bytes * 8.0) / elapsed / 1e6;
                std::fprintf(stderr,
                    "[MonoscopicVideoOutput] MEASURED fps=%.1f bitrate=%.2f Mbps "
                    "(%u frames, %.0f KB in %.2fs) target=%u Mbps\n",
                    fps, mbps, s_frames, s_bytes / 1024.0, elapsed,
                    m_Config.averageBitRate / 1000000);
                s_winStart = nowm; s_bytes = 0; s_frames = 0;
            }
        }

        // Send the frame to all connected clients with encoder stats for QoS
        util::QoS::VideoOutputStats stats;
        stats.encoderTargetBitrate = m_Config.averageBitRate;
        stats.encoderTargetFramerate = static_cast<float>(m_Config.frameRateNum) / m_Config.frameRateDen;
        // Report the real async-ring occupancy. This used to be hardcoded 0
        // with an "inline mode: no queue" comment, which stopped being true
        // when async encode was enabled: the ABR engine was told the encoder
        // was never backed up, so encoder-side congestion was invisible to it.
        stats.encoderQueueDepth =
            (m_Encoder != nullptr) ? static_cast<int64_t>(m_Encoder->GetPendingFrameCount()) : 0;
        m_Adapter.SendVideoFrame(frame, stats);

        return true;
    }

    void MonoscopicVideoOutput::ForceKeyFrame()
    {
        // AMD 1:1: MonoscopicVideoOutput::ForceKeyFrame() sets m_ForceKeyFrame = true.
        // Consumed on the next SubmitCapturedFrame() via NV_ENC_PIC_FLAG_FORCEIDR.
        m_ForceKeyFrame.store(true);
    }

    bool MonoscopicVideoOutput::EnableRecording(const std::string& filePath)
    {
        std::lock_guard<std::recursive_mutex> lk(m_Guard);
        if (m_RecordFile.is_open())
        {
            m_RecordFile.close();
        }
        m_Recording.store(false);
        if (filePath.empty())
        {
            return false;
        }
        m_RecordFile.open(filePath, std::ios::out | std::ios::binary | std::ios::trunc);
        if (!m_RecordFile.is_open())
        {
            return false;
        }
        m_RecordedBytes.store(0);
        m_RecordedFrames.store(0);
        m_Recording.store(true);
        // Force an IDR so the recording starts with SPS/PPS + a keyframe.
        m_ForceKeyFrame.store(true);
        return true;
    }

    void MonoscopicVideoOutput::StopRecording()
    {
        std::lock_guard<std::recursive_mutex> lk(m_Guard);
        m_Recording.store(false);
        if (m_RecordFile.is_open())
        {
            m_RecordFile.flush();
            m_RecordFile.close();
        }
    }

    bool MonoscopicVideoOutput::SetBitrate(uint32_t bitrate)
    {
        if (bitrate == 0 || !m_Configured)
        {
            return false;
        }

        // Accepted while NVENC is being (re)built too: the caller treats the rate
        // as applied and would not send it again.
        // Do not call NvEncReconfigureEncoder from a WebRTC/GCC callback
        // thread. The capture thread owns submission and applies this mailbox
        // after its async completion ring is drained.
        m_PendingBitrate.store(bitrate, std::memory_order_release);
        return true;
    }

    bool MonoscopicVideoOutput::SetFramerate(uint32_t num, uint32_t den)
    {
        if (m_Encoder == nullptr || !m_EncoderReady.load())
        {
            return false;
        }

        return m_Encoder->UpdateFramerate(num, den);
    }

    void MonoscopicVideoOutput::RequestFramerate(uint32_t fps)
    {
        if (fps != 0)
            m_PendingFramerate.store(fps, std::memory_order_release);
    }

    bool MonoscopicVideoOutput::SetResolution(uint32_t width, uint32_t height)
    {
        if (m_Encoder == nullptr || !m_EncoderReady.load())
        {
            return false;
        }

        if (!m_Encoder->UpdateResolution(width, height))
        {
            return false;
        }

        // After resolution change, re-extract extra data and send new init
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (!m_Encoder->GetExtraData(m_ExtraData))
        {
            return false;
        }

        ++m_InitID;

        const NSize resolution = { static_cast<int32_t>(width),
                                   static_cast<int32_t>(height) };
        // GAP 12: Use CalculateViewport() for aspect ratio preservation
        const NRect viewport = CalculateViewport();

        auto result = m_Adapter.SendVideoInit(
            m_Config.codec,
            m_InitID,
            resolution,
            viewport,
            m_Config.bitDepth,
            false,
            false,
            m_ExtraData.data(),
            m_ExtraData.size());

        return (result == Result::OK);
    }

    bool MonoscopicVideoOutput::WaitForEncoderReady(uint32_t timeoutMs)
    {
        if (m_EncoderReady.load())
        {
            return true;
        }

        std::unique_lock<std::mutex> lk(m_ReadyMutex);
        return m_ReadyCV.wait_for(lk, std::chrono::milliseconds(timeoutMs),
            [this]() { return m_EncoderReady.load() || !m_Configured; });
    }

    // ─────────────────────────────────────────────────────────────────────────
    // AMD 1:1 accessors
    // ─────────────────────────────────────────────────────────────────────────

    NSize MonoscopicVideoOutput::GetEncodedResolution() const noexcept
    {
        return { static_cast<int32_t>(m_Config.width),
                 static_cast<int32_t>(m_Config.height) };
    }

    int64_t MonoscopicVideoOutput::GetBitrateValue() const noexcept
    {
        return static_cast<int64_t>(m_Config.averageBitRate);
    }

    float MonoscopicVideoOutput::GetFramerateValue() const noexcept
    {
        if (m_Config.frameRateDen == 0) return 0.0f;
        return static_cast<float>(m_Config.frameRateNum) / static_cast<float>(m_Config.frameRateDen);
    }

    // ─────────────────────────────────────────────────────────────────────────
    // GAP 12: CalculateViewport — AMD 1:1
    //
    // AMD: `AMFRect MonoscopicVideoOutput::CalculateViewport() const noexcept`
    // Calculates viewport for aspect ratio preservation when input resolution
    // (NvFBC capture) differs from stream/encode resolution.
    //
    // When m_PreserveAspectRatio is true and aspect ratios differ:
    //   - Input narrower than stream → pillarbox (black bars on sides)
    //   - Input wider than stream → letterbox (black bars top/bottom)
    //
    // When aspect ratios match or m_PreserveAspectRatio is false:
    //   - Full frame viewport (0, 0, width, height)
    // ─────────────────────────────────────────────────────────────────────────

    NRect MonoscopicVideoOutput::CalculateViewport() const noexcept
    {
        NRect viewport = {};
        int32_t streamW = static_cast<int32_t>(m_Config.width);
        int32_t streamH = static_cast<int32_t>(m_Config.height);
        int32_t inputW = m_InputResolution.width;
        int32_t inputH = m_InputResolution.height;

        // If no input resolution tracked yet, or no aspect ratio preservation,
        // use full stream resolution as viewport.
        if (inputW <= 0 || inputH <= 0 || !m_PreserveAspectRatio)
        {
            viewport = { 0, 0, streamW, streamH };
            return viewport;
        }

        double inputAspectRatio = static_cast<double>(inputW) / static_cast<double>(inputH);
        double streamAspectRatio = static_cast<double>(streamW) / static_cast<double>(streamH);

        if (inputAspectRatio == streamAspectRatio)
        {
            // Aspect ratios match — full frame
            viewport = { 0, 0, streamW, streamH };
        }
        else if (inputAspectRatio < streamAspectRatio)
        {
            // Input is narrower than stream — pillarbox (black bars on sides)
            int32_t viewportWidth = static_cast<int32_t>(streamH * inputAspectRatio);
            viewport.left = (streamW - viewportWidth) / 2;
            viewport.right = streamW - viewport.left;
            viewport.top = 0;
            viewport.bottom = streamH;
        }
        else
        {
            // Input is wider than stream — letterbox (black bars top/bottom)
            int32_t viewportHeight = static_cast<int32_t>(streamW / inputAspectRatio);
            viewport.top = (streamH - viewportHeight) / 2;
            viewport.bottom = streamH - viewport.top;
            viewport.left = 0;
            viewport.right = streamW;
        }
        return viewport;
    }

} // namespace nsdk::video

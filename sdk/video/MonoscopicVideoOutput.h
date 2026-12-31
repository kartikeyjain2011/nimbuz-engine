/*
 * NimbusStream SDK — Monoscopic Video Output (Server Pipeline)
 *
 * AMD ref: sdk/video/MonoscopicVideoOutput.h
 * AMD equivalent: ssdk::video::MonoscopicVideoOutput
 * Namespace: nsdk::video
 *
 * Server-side pipeline: NvFBC capture → NVENC encode → transport send.
 * Manages the full encode lifecycle including init block extraction
 * (SPS/PPS/VPS or AV1 SeqHdr), frame submission, encoder output
 * retrieval, and dynamic reconfiguration (bitrate, framerate, resolution).
 *
 * NVIDIA THREADING MODEL (differs from AMD):
 *   Linux NVENC supports only the synchronous capture → encode → lock path.
 *   Windows NVENC supports the preferred asynchronous path: the capture thread
 *   submits frames while a secondary output thread waits on one completion event
 *   per bitstream buffer, locks the completed packet, and sends it. See NVENC
 *   Programming Guide §3.1 "Asynchronous mode of operation".
 *
 *   Therefore this class uses DEFERRED INITIALIZATION:
 *   - Init() stores the config but does NOT touch NVENC
 *   - The first call to SubmitCapturedFrame() (on the capture thread)
 *     initializes NVENC, extracts SPS/PPS, and sends the init block
 *   - Linux retrieves output inline after each SubmitFrame
 *   - Windows async mode runs a bounded completion worker; it never lets a
 *     capture-owned surface be reused before NVENC releases it
 *
 * GPU: NVIDIA (NvFBC + NVENC + CUDA)
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "Defines.h"
#include "FrameBudget.h"
#include "VideoTransmitterAdapter.h"
#include "encoders/VideoEncodeEngine.h"
#include "NvFBCCapture.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace nsdk::video
{
    // ─────────────────────────────────────────────────────────────────────────
    // MonoscopicVideoOutput — server-side capture → encode → send pipeline
    //
    // AMD equivalent: ssdk::video::MonoscopicVideoOutput
    //   - Wraps encoder + transmitter adapter
    //   - Manages sequence numbers and init IDs
    //   - Supports dynamic bitrate/framerate/resolution changes
    //
    // NVENC lifecycle:
    //   1. Construct with adapter, encoder, capture (main thread — no NVENC)
    //   2. Init(config) — stores config, marks init pending (main thread)
    //   3. SubmitCapturedFrame() — on first call: inits NVENC, extracts
    //      SPS/PPS, sends init block. Then: Linux encodes + locks + sends inline;
    //      Windows async mode submits while the output worker locks + sends.
    //   4. Terminate() — flushes encoder (must be called from capture thread
    //      or after capture thread has stopped)
    // ─────────────────────────────────────────────────────────────────────────

    class MonoscopicVideoOutput
    {
    public:
        /// @param adapter   Transport adapter for sending encoded frames
        /// @param encoder   NVENC encoder engine (H.264, HEVC, or AV1)
        /// @param capture   NvFBC capture instance (for resolution queries)
        MonoscopicVideoOutput(VideoTransmitterAdapter& adapter,
                              VideoEncodeEngine::Ptr encoder,
                              NvFBCCapture* capture);
        ~MonoscopicVideoOutput();

        MonoscopicVideoOutput(const MonoscopicVideoOutput&) = delete;
        MonoscopicVideoOutput& operator=(const MonoscopicVideoOutput&) = delete;

        /// Store encoder config and mark initialization as pending.
        /// Does NOT touch NVENC — actual init happens on the capture thread
        /// during the first SubmitCapturedFrame() call.
        /// @param config  Encoder configuration (codec, resolution, bitrate, etc.)
        /// @return true on success (config stored)
        bool Init(const EncoderConfig& config);

        /// Flush and terminate the encoder.
        /// Must be called after the capture thread has stopped (or from it).
        void Terminate();

        /// Submit a captured CUDA frame for encoding. Linux retrieves and sends
        /// inline because NVENC only supports synchronous mode there. On Windows
        /// async mode signals a dedicated output worker, as required by NVIDIA's
        /// completion-event contract.
        ///
        /// On the FIRST call (capture thread, CUDA context current):
        ///   - Initializes NVENC (opens session, allocates buffers)
        ///   - Extracts SPS/PPS and sends init block to clients
        ///
        /// On every call:
        ///   - Calls SubmitFrame
        ///   - Sync mode: GetEncodedFrame → SendVideoFrame inline
        ///   - Windows async mode: wakes the output worker, which waits for the
        ///     matching completion event then locks and sends in submission order
        ///
        /// @param input      CUdeviceptr to NV12/P010 surface
        /// @param pitch      Pitch of the input surface in bytes
        /// @param originPts  Original capture timestamp (microseconds)
        /// @return true if the frame was encoded and sent, or skipped to hold the bitrate
        bool SubmitCapturedFrame(CUdeviceptr input, uint32_t pitch, npts originPts);

        /// Force the encoder to produce an IDR/Key frame on the next submission.
        void ForceKeyFrame();

        // ── Dynamic reconfiguration ─────────────────────────────────────────
        // These are thread-safe: they set atomic flags that are applied on the
        // next SubmitCapturedFrame() call (on the capture thread).

        /// Change bitrate on-the-fly.
        bool SetBitrate(uint32_t bitrate);

        /// Change framerate on-the-fly.
        bool SetFramerate(uint32_t num, uint32_t den);

        /// Queue a frame-rate reconfigure for the capture thread, applied like a
        /// queued bitrate change (between completed async outputs).
        void RequestFramerate(uint32_t fps);

        /// Change resolution on-the-fly (requires maxWidth/maxHeight at init).
        bool SetResolution(uint32_t width, uint32_t height);

        /// Rebuild NVENC at width x height, capture thread only. On failure the
        /// previous size is restored; returns whether the new size is in force.
        bool ResizeOnCaptureThread(uint32_t width, uint32_t height);

        /// Replace the encoder and its input format, capture thread only (live
        /// SDR <-> HDR switch). On failure the previous encoder is restored.
        bool SwitchEncoderOnCaptureThread(VideoEncodeEngine::Ptr encoder, PixelFormat inputFormat,
                                          HDRType hdrType, uint32_t bitDepth);

        // ── AMD 1:1 accessors ────────────────────────────────────────────────

        /// AMD 1:1: GetEncodedResolution() — returns current stream resolution.
        NSize GetEncodedResolution() const noexcept;

        /// AMD 1:1: GetBitrate() — returns current target bitrate.
        int64_t GetBitrateValue() const noexcept;

        /// AMD 1:1: GetFramerate() — returns current target framerate.
        float GetFramerateValue() const noexcept;

        // ── Accessors ────────────────────────────────────────────────────────

        /// Returns true once the encoder has been initialized on the capture
        /// thread (i.e., after the first successful SubmitCapturedFrame).
        inline bool IsInitialized() const noexcept { return m_EncoderReady.load(); }

        /// Returns true once Init() has been called (config stored, pending
        /// actual NVENC init on capture thread).
        inline bool IsConfigured() const noexcept { return m_Configured; }

        inline int64_t GetSequenceNumber() const noexcept { return m_SequenceNumber.load(); }

        /// Block until the encoder is initialized on the capture thread.
        /// Useful for callers that need to wait for SPS/PPS before proceeding.
        /// @param timeoutMs  Max wait time in milliseconds (0 = no wait)
        /// @return true if encoder is ready, false on timeout
        bool WaitForEncoderReady(uint32_t timeoutMs = 5000);

        /// Set a callback for Reference Picture Invalidation.
        /// Per NVIDIA NVENC PG v13.0 §8.13: when the client detects a corrupt
        /// frame, it sends the frame's inputTimeStamp back to the server via
        /// DataChannel. The server calls NvEncInvalidateRefFrames(timestamp)
        /// to prevent subsequent frames from referencing the corrupt frame.
        ///
        /// This is NVIDIA's primary error recovery mechanism for streaming.
        /// NOT PLI/FIR (NVIDIA hardware ignores those).
        using InvalidateRefFrameCallback = std::function<bool(npts& outTimestamp)>;
        void SetInvalidateRefFrameCallback(InvalidateRefFrameCallback cb) { m_InvalidateRefFrameCb = std::move(cb); }

        /// Enable recording of the encoded NVENC bitstream to a raw Annex-B
        /// file (.h264/.h265). This is a passive TEE on the existing encoded
        /// output — it does NOT add any CPU copy on the capture/encode path
        /// beyond appending the already-CPU-resident bitstream bytes to a file
        /// (the bitstream is already host-side after NvEncLockBitstream).
        /// Used by the capture self-test to produce a viewable recording of
        /// exactly what the encoder emits. Pass an empty path to disable.
        /// @return true if the file was opened for writing.
        bool EnableRecording(const std::string& filePath);

        /// Stop recording and flush/close the file (if open).
        void StopRecording();

    private:
        /// Perform the actual NVENC initialization on the calling thread.
        /// Called from SubmitCapturedFrame() on the capture thread.
        /// CUDA context must be current.
        bool InitEncoderOnCaptureThread();

        /// Tear down NVENC and bring it up with `config` on `encoder`, falling
        /// back to the current pair if that fails.
        bool RebuildOnCaptureThread(VideoEncodeEngine::Ptr encoder, const EncoderConfig& config);

        /// Retrieve encoded output from NVENC and send via adapter. In Windows
        /// async mode this executes exclusively on the output worker after the
        /// hardware signals the matching completion event.
        bool RetrieveAndSendEncodedFrame();

        void StartOutputThread();
        void StopOutputThread();
        void OutputThreadFunc();

        /// GAP 12: AMD 1:1 — CalculateViewport().
        /// AMD: `AMFRect CalculateViewport() const noexcept`
        /// Calculates viewport for aspect ratio preservation when input
        /// resolution differs from stream/encode resolution.
        /// Returns letterbox/pillarbox viewport coordinates.
        NRect CalculateViewport() const noexcept;

    private:
        VideoTransmitterAdapter&        m_Adapter;
        VideoEncodeEngine::Ptr          m_Encoder;
        NvFBCCapture*                   m_Capture;

        EncoderConfig                   m_Config;
        std::vector<uint8_t>            m_ExtraData;    // SPS/PPS or SeqHdr
        transport_common::InitID        m_InitID        = 0;
        std::atomic<int64_t>            m_SequenceNumber{0};
        std::atomic<bool>               m_ForceKeyFrame{false};

        // Deferred init state (NVIDIA threading model)
        bool                            m_Configured    = false;  // Init() called
        std::atomic<bool>               m_EncoderInitPending{false}; // waiting for capture thread
        std::atomic<bool>               m_EncoderReady{false};       // NVENC session open
        uint32_t                        m_InitRetryCount = 0;        // NVENC init retry counter
        std::chrono::steady_clock::time_point m_NextInitAttempt{};   // NVENC init backoff

        // FPS measurement (AMD 1:1: SubmitInput measures actual capture FPS)
        std::chrono::steady_clock::time_point m_FpsMeasureStart{};
        uint32_t                        m_FpsMeasureCount = 0;

        // Condition variable for WaitForEncoderReady()
        std::mutex                      m_ReadyMutex;
        std::condition_variable         m_ReadyCV;

        mutable std::recursive_mutex    m_Guard; // AMD: AMFCriticalSection (recursive)

        // Reference Picture Invalidation callback (NVIDIA §8.13)
        InvalidateRefFrameCallback m_InvalidateRefFrameCb;

        // ── Optional recording sink (capture self-test / diagnostics) ────────
        // Passive tee of the encoded Annex-B bitstream to a file. Guarded by
        // m_Guard. Does not affect the zero-copy capture→NVENC path.
        std::ofstream                   m_RecordFile;
        std::atomic<bool>               m_Recording{false};
        std::atomic<uint64_t>           m_RecordedBytes{0};
        std::atomic<uint32_t>           m_RecordedFrames{0};

        // ── GAP 12: Input resolution tracking for CalculateViewport ──────────
        // AMD: m_InputResolution, m_PreserveAspectRatio
        // Tracks the NvFBC capture resolution (may differ from encode resolution)
        // for correct viewport/letterbox calculation.
        NSize                           m_InputResolution   = {0, 0};
        bool                            m_PreserveAspectRatio = true;

        // ── Issue #2: reusable output buffers (per-frame alloc elimination) ──
        // When m_ReuseOutputBuffers is true, RetrieveAndSendEncodedFrame() fills
        // one persistent bitstream vector (capacity is retained across frames)
        // and recycles one persistent NBuffer, instead of allocating a fresh
        // std::vector + two make_shared per frame. Safe because the WebRTC
        // session copies the NALUs into its own GstBuffer synchronously inside
        // SendVideoFrame, and the retrieve→send path runs sequentially on the
        // single capture thread. Default OFF (set via EncoderConfig.reuseOutputBuffers
        // or env NIMBUS_PREALLOC_BITSTREAM=1). NVIDIA NvEncoderCuda buffer-reuse
        // pattern applied to the output side.
        bool                                    m_ReuseOutputBuffers = false;
        std::shared_ptr<std::vector<uint8_t>>   m_ReuseBitstream;     // persistent, capacity retained
        transport_common::NBufferPtr            m_ReuseNBuffer;       // persistent NBuffer recycled per frame

        // NVENC's Windows async model owns a completion event per bitstream
        // buffer. Capture remains on the CUDA/NvFBC thread; this worker only
        // waits, locks the completed output, and hands it to the transport.
        std::thread                             m_OutputThread;
        std::mutex                              m_OutputWakeMutex;
        std::condition_variable                 m_OutputWakeCV;
        std::atomic<bool>                       m_OutputThreadStop{false};
        std::atomic<bool>                       m_OutputThreadRunning{false};

        // Reconfiguration requests originate on WebRTC/GCC and QoS threads,
        // but NVENC session mutation must happen on the capture/submit thread.
        // Bitrate-first ABR writes this mailbox; SubmitCapturedFrame applies it
        // only between completed async output buffers.
        std::atomic<uint32_t>                   m_PendingBitrate{0};

        // Number of consecutive frames a pending bitrate change has been held
        // back waiting for the async output ring to drain. Bounded so that a
        // ring which never empties (precisely the sustained-overload case that
        // ABR exists to resolve) cannot suppress the reconfigure forever.
        uint32_t                                m_BitrateDeferrals{0};

        // NVENC rejected the pending bitrate: do not retry it before this time.
        std::chrono::steady_clock::time_point   m_NextBitrateTry{};

        // Player frame-rate switch mailbox; same capture-thread contract and
        // bounded deferral as m_PendingBitrate.
        std::atomic<uint32_t>                   m_PendingFramerate{0};
        uint32_t                                m_FramerateDeferrals{0};

        // Holds an encoder that overruns its target; see FrameBudget.h.
        FrameBudget                             m_FrameBudget;
        uint64_t                                m_BudgetSkips{0};
        std::chrono::steady_clock::time_point   m_NextBudgetLog{};
    };

} // namespace nsdk::video

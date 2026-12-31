// MIT License — Copyright (c) 2025 NimbusPlay
//
// AVStreamer — A/V capture pump + callback handler
//
// AMD ref: samples/RemoteDesktopServer/AVStreamer.h
// AMD equivalent: AVStreamer (implements VideoSenderCallback, VideoStatsCallback,
//                 AudioSenderCallback, QoSCallback)
//
// Owns the video and audio capture threads. Starts/stops capture based on
// subscriber count. Implements all transport callbacks for video/audio
// stream management. Receives QoS events and adjusts encoder parameters.
//
// AMD → NimbusStream mapping:
//   amf::AMFComponent* videoCapture → nsdk::video::NvFBCCapture*
//   amf::AMFComponent* audioCapture → (PulseAudio capture, future)
//   amf::AMFThread → std::thread + std::atomic<bool>
//   amf::AMFCriticalSection → std::recursive_mutex
//   amf::AMFCurrentTime → std::chrono

#pragma once

#include "sdk/video/MonoscopicVideoOutput.h"
#include "sdk/video/VideoTransmitterAdapter.h"
#include "sdk/video/NvFBCCapture.h"
#include "sdk/video/StreamModePolicy.h"
#include "sdk/audio/AudioOutput.h"
#include "sdk/audio/AudioTransmitterAdapter.h"
#include "sdk/transports/transport-common/ServerTransport.h"
#include "sdk/util/QoS/QoS.h"
#include "sdk/util/pipeline/TimestampCalibrator.h"
#include "sdk/util/latency/LatencyBudgetController.h"

#include <cuda.h>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <atomic>
#include <set>
#include <string>

namespace nsdk
{
    class AVStreamer :
        public transport_common::ServerTransport::VideoSenderCallback,
        public transport_common::ServerTransport::VideoStatsCallback,
        public transport_common::ServerTransport::AudioSenderCallback,
        public util::QoS::QoSCallback
    {
    public:
        typedef std::shared_ptr<AVStreamer> Ptr;

        AVStreamer();
        ~AVStreamer();

        /// AMD pattern: Init receives all pipeline components.
        /// videoCapture = NvFBCCapture (our NVIDIA equivalent of AMFComponent*)
        /// cudaCtx = shared CUDA context for NvFBC→NVENC zero-copy
        bool Init(video::NvFBCCapture* videoCapture,
                  video::MonoscopicVideoOutput* videoOutput,
                  video::VideoTransmitterAdapter::Ptr videoTransmitterAdapter,
                  audio::AudioOutput::Ptr audioOutput,
                  audio::TransmitterAdapter::Ptr audioTransmitterAdapter,
                  util::QoS::Ptr qos,
                  CUcontext cudaCtx);

        void Terminate();

        void OnSessionDisconnected(transport_common::SessionHandle session);

        // ── Capture self-test (no WebRTC client needed) ──────────────────────
        // Runs the REAL production path on a CUDA-bound capture thread:
        //   NvFBCCapture::InitOnCaptureThread() -> GrabFrame() (DXGI Desktop
        //   Duplication on the NVIDIA vGPU display) -> MonoscopicVideoOutput::
        //   SubmitCapturedFrame() (NVENC encode). Runs for `seconds`, then
        //   reports captured frame count, measured FPS, and encoder stats.
        // Returns true if at least one frame was captured AND encoded.
        struct SelfTestResult
        {
            bool      ok = false;
            uint32_t  framesCaptured = 0;
            uint32_t  framesEncoded  = 0;
            double    seconds = 0.0;
            double    captureFps = 0.0;
            double    encodeFps  = 0.0;
            uint32_t  width = 0, height = 0;
            uint32_t  sessionRecreations = 0;
            std::string note;
            std::string recordPath;   // set if recording was written
        };
        SelfTestResult RunCaptureSelfTest(double seconds, const std::string& recordPath = "");

        // ── VideoSenderCallback (AMD 1:1) ────────────────────────────────────
        void OnVideoStreamSubscribed(transport_common::SessionHandle session, transport_common::StreamID streamID) override;
        void OnVideoStreamUnsubscribed(transport_common::SessionHandle session, transport_common::StreamID streamID) override;
        void OnReadyToReceiveVideo(transport_common::SessionHandle session, transport_common::StreamID streamID, transport_common::InitID initID) override;
        void OnForceUpdateRequest(transport_common::StreamID streamID) override;
        void OnVideoRequestInit(transport_common::SessionHandle session, transport_common::StreamID streamID) override;
        void OnBitrateChangeReceiverRequest(transport_common::SessionHandle session, transport_common::StreamID streamID, int64_t bitrate) override;
        void OnFramerateChangeReceiverRequest(transport_common::SessionHandle session, transport_common::StreamID streamID, float framerate) override;
        void OnResolutionChangeReceiverRequest(transport_common::SessionHandle session, transport_common::StreamID streamID, const NSize& resolution) override;

        // ── Live frame-rate switch (control channel 0xC8 / 0xC9) ─────────────
        bool OnFramerateSwitchRequest(transport_common::SessionHandle session, transport_common::StreamID streamID,
                                      uint32_t fps, uint32_t sequence,
                                      transport_common::FramerateSwitchReply reply) override;
        bool GetFramerateSwitchState(transport_common::StreamID streamID,
                                     transport_common::FramerateSwitchState& state) const override;

        /// Sets the capture display to refresh at least `minHz` times a second and
        /// returns the refresh in force afterwards (0 when unknown).
        using DisplayRefreshSetter = std::function<uint32_t(uint32_t minHz)>;

        /// Enables live frame-rate switching up to `maxFps`. Without this call
        /// every switch request is answered as unsupported.
        void EnableFramerateSwitching(uint32_t currentFps, uint32_t maxFps, uint32_t displayHz,
                                      DisplayRefreshSetter setDisplayRefresh);

        // ── Live resolution switch (control channel 0xC6 / 0xC7) ─────────────
        bool OnResolutionSwitchRequest(transport_common::SessionHandle session, transport_common::StreamID streamID,
                                       uint8_t code, uint32_t sequence,
                                       transport_common::ResolutionSwitchReply reply) override;
        bool GetResolutionSwitchState(transport_common::StreamID streamID,
                                      transport_common::ResolutionSwitchState& state) const override;

        // ── Any-size switch (control channel 0xCB / 0xCC / 0xCF) ─────────────
        bool OnVideoModeRequest(transport_common::SessionHandle session, transport_common::StreamID streamID,
                                uint32_t width, uint32_t height, uint32_t sequence,
                                transport_common::VideoModeReply reply) override;
        bool GetVideoModeState(transport_common::StreamID streamID,
                               transport_common::VideoModeState& state) const override;
        std::vector<transport_common::VideoModeInfo> GetVideoModes(transport_common::StreamID streamID) const override;

        /// Sets the capture display to width x height, keeping a refresh of at
        /// least `minHz` where offered; returns whether that size is now in force
        /// and the refresh with it.
        using DisplayModeSetter = std::function<bool(uint32_t width, uint32_t height, uint32_t minHz,
                                                     uint32_t& refreshHz)>;

        /// Enables live resolution switching between the display's `modes` within
        /// `limits`. Without this call every request is answered unsupported.
        void EnableResolutionSwitching(uint32_t activeWidth, uint32_t activeHeight,
                                       const video::ModeLimits& limits,
                                       const std::vector<video::DisplayMode>& modes,
                                       DisplayModeSetter setDisplayMode);

        // ── HDR10 per session ────────────────────────────────────────────────
        void OnSessionStart(transport_common::StreamID streamID, const SessionPicture& limit,
                            const SessionPicture& start) override;
        bool OnDynamicRangeRequest(transport_common::StreamID streamID, bool hdr10) override;

        /// Turns HDR on or off on the capture display; true if it took effect.
        using DisplayHdrSetter = std::function<bool(bool enable)>;

        /// Allows HDR10 sessions. `hdrEncoder` must already have passed a trial
        /// 10-bit init on this GPU; `sdrEncoder` is the launch encoder.
        void EnableHdr(video::VideoEncodeEngine::Ptr hdrEncoder, video::VideoEncodeEngine::Ptr sdrEncoder,
                       DisplayHdrSetter setDisplayHdr);

        // ── VideoStatsCallback (AMD 1:1) ─────────────────────────────────────
        void OnVideoStats(transport_common::SessionHandle session, transport_common::StreamID streamID,
                          const transport_common::ServerTransport::VideoStatsCallback::Stats& stats) override;
        void OnOriginPts(transport_common::SessionHandle session, transport_common::StreamID streamID, npts originPts) override;

        // ── AudioSenderCallback (AMD 1:1) ────────────────────────────────────
        void OnAudioStreamSubscribed(transport_common::SessionHandle session, transport_common::StreamID streamID) override;
        void OnAudioStreamUnsubscribed(transport_common::SessionHandle session, transport_common::StreamID streamID) override;
        void OnReadyToReceiveAudio(transport_common::SessionHandle session, transport_common::StreamID streamID, transport_common::InitID initID) override;
        void OnAudioRequestInit(transport_common::SessionHandle session, transport_common::StreamID streamID) override;

        // ── QoSCallback (AMD 1:1) ────────────────────────────────────────────
        void OnQoSFpsChange(transport_common::StreamID streamID, float newFps) override;
        void OnQoSBitrateChange(transport_common::StreamID streamID, int64_t newBitrate) override;
        void OnQoSPanic(transport_common::StreamID streamID, util::QoS::QoSPanic reason) override;
        void OnQoSPanicEnded(transport_common::StreamID streamID) override;

    private:
        /// NvFBC capture loop — grabs frames, copies to owned buffer, submits to encoder.
        /// AMD equivalent: AVStreamer::CaptureVideo() called from VideoCaptureThread::Run()
        void CaptureVideo();

        void StopVideoCaptureIfNecessary();
        void StopAudioCaptureIfNecessary();

        void OnBitrateChangeByQoS(int64_t bitrate, transport_common::StreamID streamID);
        void OnFramerateChangeByQoS(float framerate, transport_common::StreamID streamID);

        /// Applies a QoS or receiver frame rate, clamped to the player's pick
        /// (only reductions gate frames); returns the rate now in force.
        float ApplyReducedFramerate(float framerate);

        /// Capture thread: retargets display refresh, capture pacing and the
        /// encoder for a queued switch, then answers the client.
        void ApplyPendingFramerateSwitch();
        transport_common::FramerateSwitchState FramerateStateLocked() const;

        /// Capture thread: display mode, capture session and NVENC for a queued
        /// resolution switch, rolled back on any failure, then answers the client.
        void ApplyPendingResolutionSwitch();
        /// Capture thread: display HDR, capture format and encoder for the session
        /// that is connecting.
        void ApplyPendingDynamicRange();
        bool RecreateCapture();
        bool ApplyResolutionLocked(uint32_t width, uint32_t height, uint32_t minHz, uint32_t& refreshHz);
        transport_common::VideoModeState VideoModeStateLocked() const;
        transport_common::ResolutionSwitchState ToLadderState(const transport_common::VideoModeState& state) const;

        /// Capture thread: capture pacing, encoder and QoS at the player's rate,
        /// or at the display's when it cannot refresh that fast.
        void ApplyFramerateForDisplay(uint32_t displayHz);

        /// Video capture thread function
        void VideoCaptureThreadFunc();

    private:
        mutable std::recursive_mutex                              m_Guard;

        // Video pipeline
        video::NvFBCCapture*                            m_VideoCapture          = nullptr;
        video::MonoscopicVideoOutput*                   m_VideoOutput           = nullptr;
        video::VideoTransmitterAdapter::Ptr             m_VideoTransmitterAdapter;

        // Audio pipeline
        audio::AudioOutput::Ptr                         m_AudioOutput;
        audio::TransmitterAdapter::Ptr                  m_AudioTransmitterAdapter;

        // QoS
        util::QoS::Ptr                                  m_QoS;

        // CUDA context (for capture thread)
        CUcontext                                       m_CudaCtx              = nullptr;

        // Owned CUDA buffer for frame copy (NvFBC buffer only valid until next grab)
        CUdeviceptr                                     m_OwnedCudaBuffer      = 0;
        size_t                                          m_OwnedCudaBufferSize  = 0;

        // ── Phase 1 zero-copy input ──────────────────────────────────────────
        // When true, CaptureVideo() skips the copy into m_OwnedCudaBuffer and
        // submits the capture's own stable CUDA buffer (info.cudaPtr) directly.
        // Default on Windows; elsewhere NIMBUS_ZEROCOPY_INPUT=1, which also
        // lets the encoder register that buffer with NVENC instead of copying.
        bool                                            m_ZeroCopyInput        = false;

        // Origin PTS tracking (AMD pattern)
        npts                                            m_LastOriginPts        = 0;
        npts                                            m_TimeOfLastOriginPts  = 0;

        // Per-stream session tracking (AMD pattern)
        std::set<transport_common::SessionHandle>       m_SessionsVideo;
        std::set<transport_common::SessionHandle>       m_SessionsAudio;
        // Leaf lock for m_SessionsVideo and m_QoS, taken in addition to m_Guard by
        // writers. OnVideoStats runs under the transport's session lock, which other
        // threads take while holding m_Guard, so it may only use this one. Never
        // call out while holding it.
        std::mutex                                      m_VideoSessionsMutex;
        // m_SessionsVideo.size(), readable by the capture loop without m_Guard.
        std::atomic<size_t>                             m_VideoViewers{0};

        // Video capture thread (AMD: VideoCaptureThread : AMFThread)
        std::thread                                     m_VideoCaptureThread;
        std::atomic<bool>                               m_VideoCaptureRunning{false};
        std::atomic<bool>                               m_VideoCaptureStopRequested{false};

        // ── BUG 1 FIX: Frame skipping for NvFBC push model ──────────────────
        // AMD calls videoCapture->SetProperty(AMF_DISPLAYCAPTURE_FRAMERATE, ...)
        // to slow down capture. NvFBC push model ignores dwSamplingRateMs —
        // capture rate is driven by display refresh. There is NO NvFBC API to
        // set capture framerate with push model enabled.
        //
        // NVIDIA-correct fix: skip frames in CaptureVideo() when target FPS
        // is lower than capture FPS. When QoS drops to 30fps, skip every other
        // NvFBC frame instead of submitting all 60 to the encoder.
        std::atomic<float>                              m_TargetCaptureFps{0.0f};  // 0 = no limit (use all frames)
        std::chrono::steady_clock::time_point           m_NextSubmitSlot{};        // capture thread only

        // ── Live frame-rate switch ───────────────────────────────────────────
        // Requests arrive on a DataChannel thread; display, capture and NVENC
        // changes belong to the capture thread, so one request is queued at a
        // time and later ones are answered BUSY until it lands.
        struct PendingFramerateSwitch
        {
            uint32_t                                fps      = 0;
            uint32_t                                sequence = 0;
            bool                                    clamped  = false;
            transport_common::FramerateSwitchReply  reply;
        };
        mutable std::mutex                              m_FpsSwitchMutex;
        bool                                            m_FpsSwitchEnabled  = false;
        bool                                            m_FpsSwitchApplying = false;
        uint32_t                                        m_FpsActive         = 0;
        uint32_t                                        m_FpsWanted         = 0;   // player's pick; the display may cap it
        uint32_t                                        m_FpsCeiling        = 0;   // of this player's plan
        uint32_t                                        m_FpsServerCeiling  = 0;
        uint32_t                                        m_DisplayHz         = 0;
        DisplayRefreshSetter                            m_SetDisplayRefresh;
        std::optional<PendingFramerateSwitch>           m_PendingFpsSwitch;

        // ── Live resolution switch (same queueing model as the frame rate) ───
        struct PendingResolutionSwitch
        {
            uint32_t                                width    = 0;
            uint32_t                                height   = 0;
            uint32_t                                sequence = 0;
            bool                                    clamped  = false;
            transport_common::VideoModeReply        reply;
        };
        mutable std::mutex                              m_ResSwitchMutex;
        bool                                            m_ResSwitchEnabled  = false;
        bool                                            m_ResSwitchApplying = false;
        uint32_t                                        m_ResWidth          = 0;
        uint32_t                                        m_ResHeight         = 0;
        video::ModeLimits                               m_ResLimits;         // of this player's plan
        video::ModeLimits                               m_ResServerLimits;
        std::vector<video::DisplayMode>                 m_ResModes;          // usable ones
        std::vector<video::DisplayMode>                 m_ResServerModes;
        DisplayModeSetter                               m_SetDisplayMode;
        std::optional<PendingResolutionSwitch>          m_PendingResSwitch;

        // HDR10: the encoders and the setter are fixed before clients connect.
        video::VideoEncodeEngine::Ptr                   m_HdrEncoder;
        video::VideoEncodeEngine::Ptr                   m_SdrEncoder;
        DisplayHdrSetter                                m_SetDisplayHdr;
        std::atomic<bool>                               m_HdrAvailable{false};
        std::atomic<bool>                               m_HdrWanted{false};
        bool                                            m_HdrActive = false;   // capture thread

        // ── BUG 2 FIX: TimestampCalibrator (AMD 1:1) ────────────────────────
        // AMD: m_TimestampCalibrator.SubmitVideo(frame) in CaptureVideo()
        //      m_TimestampCalibrator.SubmitAudio(buffer) in CaptureAudio()
        // Synchronizes video and audio timestamps for A/V sync.
        util::TimestampCalibrator                       m_TimestampCalibrator;

        // ── Latency Budget Controller ────────────────────────────────────────
        // Adaptive capture interval + jitter prediction + PID buffer control.
        // Initialized in ServerAppLinux::InitStreamer() after ABREngine/QoS.
        std::shared_ptr<util::LatencyBudgetController>  m_LatencyController;

    public:
        /// Set the latency budget controller (called from ServerAppLinux::InitStreamer)
        void SetLatencyController(std::shared_ptr<util::LatencyBudgetController> controller)
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            m_LatencyController = std::move(controller);
        }
    };

} // namespace nsdk

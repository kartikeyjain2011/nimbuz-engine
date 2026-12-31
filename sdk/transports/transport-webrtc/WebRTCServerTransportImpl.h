// SPDX-License-Identifier: GPL-3.0-only
// Parts of this file come from Sunshine (https://github.com/LizardByte/Sunshine),
// Copyright (c) LizardByte and the Sunshine contributors, GPL-3.0-only.
// Changed for the Nimbuz streaming engine by NimbusPlay, 2025-2026.
// This notice goes before any other licence note in this file.

/*
 * NimbusStream SDK -- WebRTC Server Transport Implementation (GStreamer webrtcbin)
 *
 * AMD reference: transport-amd/ServerTransportImpl.h
 * NVIDIA reference: Omniverse StreamSDK IServer (webrtc type)
 *
 * This class:
 *   - Implements all ServerTransport pure virtual methods
 *   - Creates WebRTCServerSessionImpl instances (one GstPipeline + webrtcbin
 *     per client)
 *   - Manages session lifecycle and routing
 *   - Runs WebSocket signaling server for SDP/ICE exchange
 *   - Runs HTTP health/control endpoints (NVCF pattern)
 *   - Feeds pre-encoded H.264/HEVC NALUs into the session's GStreamer appsrc
 *     (GStreamer rtph264pay/rtph265pay handle RTP packetization)
 *
 * Namespace: nsdk::transport_webrtc
 * MIT License -- Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "../transport-common/ServerTransport.h"
#include "WebRTCServerInitParams.h"
#include "WebRTCServerSessionImpl.h"
#include "WebAppProtocol.h"
#include "SignalingHandler.h"
#ifdef NSDK_HAS_CENTRAL_SIGNALING
#include "CentralizedSignalingClient.h"
#endif
#include "video/ABREngine.h"
#include "util/telemetry/QoSMetricsExporter.h"

#include <map>
#include <mutex>
#include <atomic>
#include <memory>
#include <thread>
#include <string>
#include <chrono>
#include <vector>
#include <functional>

namespace nsdk::transport_webrtc
{
    using namespace nsdk::transport_common;

    // =========================================================================
    // WebRTCServerTransportImpl
    //
    // AMD pattern: ServerTransportImpl
    //   - Start() -> initialize transport, start listening
    //   - Shutdown() -> stop all sessions, cleanup
    //   - SendVideoFrame() -> route to session -> RTP packetize -> send
    //   - SendAudioBuffer() -> route to session -> RTP packetize -> send
    //   - Callbacks fire when clients connect/subscribe/send input
    //
    // NVIDIA NVCF pattern:
    //   - Container exposes health + signaling + media ports
    //   - Orchestrator injects STUN creds via REST
    //   - Single session per container (exit after disconnect)
    // =========================================================================

    class WebRTCServerTransportImpl : public ServerTransport
    {
    public:
        typedef std::shared_ptr<WebRTCServerTransportImpl> Ptr;

        WebRTCServerTransportImpl();
        ~WebRTCServerTransportImpl() override;

        // -- ServerTransport interface: Lifecycle --

        Result Start(const ServerInitParameters& params) override;
        Result Shutdown() override;

        // -- ServerTransport interface: Session management --

        size_t GetActiveConnectionCount() const noexcept override;
        bool   IsSessionActive(SessionHandle session) const noexcept override;
        Result Disconnect(SessionHandle session) noexcept override;
        Result DisconnectAllSessions() noexcept override;

        // -- ServerTransport interface: Video --

        Result SendVideoInit(SessionHandle session, const char* codec, StreamID streamID, InitID initID,
                             const NSize& streamResolution, const NRect& viewport, uint32_t bitDepth,
                             bool stereoscopic, bool foveated,
                             const void* initBlock, size_t initBlockSize) override;

        Result SendVideoFrame(SessionHandle session, StreamID streamID,
                              const TransmittableVideoFrame& frame) override;

        // -- ServerTransport interface: Audio --

        Result SendAudioInit(SessionHandle session, const char* codec, StreamID streamID, InitID initID,
                             uint32_t channels, uint32_t layout, NAudioFormat format, uint32_t samplingRate,
                             const void* initBlock, size_t initBlockSize) override;

        Result SendAudioBuffer(SessionHandle session, StreamID streamID,
                               const TransmittableAudioBuffer& buf) override;

        // -- ServerTransport interface: Controllers --

        Result SendControllerEvent(const char* controlID, const NCtlEvent* pEvent) override;
        void SendGamepadRumble(const nsdk::ctls::svr::GamepadRumbleMessage& message) override;

        // -- ServerTransport interface: Cursor --

        Result SetCursor(const Cursor& cursor) override;
        Result MoveCursor(float x, float y) override;
        Result HideCursor() override;

        // -- ServerTransport interface: Application messages --

        Result SendApplicationMessage(SessionHandle session, const void* msg, size_t size) override;

        // -- ServerTransport interface: Security --

        Result SetSessionSecurity(SessionHandle session, const char* cipherPassphrase) override;

        // -- ServerTransport interface: Resize (NVIDIA Omniverse pattern) --

        Result ResizeVideoStreamStatic(StreamID streamID, int32_t width, int32_t height) override;
        Result ResizeVideoStreamDynamic(SessionHandle session, StreamID streamID,
                                        int32_t width, int32_t height) override;

        // -- ServerTransport interface: CUDA buffer streaming --

        Result StreamVideoCudaBuffer(
            void* cudaBuffer, size_t pitchBytes,
            int32_t width, int32_t height,
            CudaBufferFormat format = CudaBufferFormat::NV12,
            SessionHandle session = 0,
            StreamID streamID = DEFAULT_STREAM) override;

        // -- Internal: called by WebRTCServerSessionImpl --

        void OnSessionConnected(SessionHandle handle, const std::string& clientID);
        void OnSessionDisconnected(SessionHandle handle,
                                   ServerTransport::ConnectionManagerCallback::DisconnectReason reason);
        void OnInputEvent(SessionHandle handle, const std::string& controlID, const NCtlEvent& event);
        nsdk::ctls::svr::ControllerAttachmentResponse AttachGamepad(
            SessionHandle handle,
            const nsdk::ctls::svr::ControllerAttachmentRequest& request);
        bool DetachGamepad(
            SessionHandle handle,
            uint8_t slot,
            uint32_t generation,
            uint32_t sequence,
            bool legacy);
        nsdk::ctls::svr::ControllerAttachmentResponse KeepGamepadLeaseAlive(
            SessionHandle handle,
            uint8_t slot,
            uint32_t generation,
            uint32_t sequence);
        bool DispatchGamepadInput(
            SessionHandle handle,
            uint8_t slot,
            uint32_t generation,
            uint32_t sequence,
            bool legacy,
            const char* eventID,
            const NCtlEvent& event);
        bool DispatchGamepadAnalog(
            SessionHandle handle,
            uint8_t slot,
            uint32_t generation,
            uint32_t sequence,
            const nsdk::ctls::svr::GamepadAnalogState& state);
        void ReleaseGamepadLeases(SessionHandle handle);
        void OnServiceMessage(SessionHandle handle, const void* data, size_t size);

        // -- Live frame-rate switch (control channel 0xC8 / 0xC9) --
        // False when the application cannot switch; otherwise the answer is
        // delivered to the session asynchronously.
        bool RequestFramerateChange(SessionHandle handle, uint32_t fps, uint32_t sequence);
        bool GetFramerateState(FramerateSwitchState& state) const;
        // -- Live resolution switch (control channel 0xC6 / 0xC7), same contract --
        bool RequestResolutionChange(SessionHandle handle, uint8_t code, uint32_t sequence);
        bool GetResolutionState(ResolutionSwitchState& state) const;
        // -- Any-size switch (0xCB / 0xCC / 0xCF), same contract --
        bool RequestVideoMode(SessionHandle handle, uint32_t width, uint32_t height, uint32_t sequence);
        bool GetVideoModeState(VideoModeState& state) const;
        std::vector<VideoModeInfo> GetVideoModes() const;
        // -- Player bitrate limit (0xCD / 0xCE); 0 removes it --
        void SetBitrateLimit(int64_t limitBps);
        int64_t GetEncoderBitrate() const;
        void OnVideoSubscribed(SessionHandle handle, StreamID streamID);
        void OnAudioSubscribed(SessionHandle handle, StreamID streamID);
        void OnVideoStats(SessionHandle handle, StreamID streamID,
                          const ServerTransport::VideoStatsCallback::Stats& stats);

        // -- IDR / keyframe request (Sunshine 1:1) --
        // Sunshine: client control packet IDX_REQUEST_IDR_FRAME (0x0302) ->
        //   session->video.idr_events->raise(true) -> encode_run loop calls
        //   session->request_idr_frame() -> NVENC encode_frame(force_idr=true).
        // WebRTC-native trigger: the browser sends RTCP PLI/FIR when it needs a
        //   keyframe (on connect + on packet loss). webrtcbin surfaces this as a
        //   "GstForceKeyUnit" custom upstream event on the video sink pad. The
        //   session's pad probe catches it and calls RequestKeyFrame(), which
        //   routes to OnForceUpdateRequest -> AVStreamer -> ForceKeyFrame().
        void RequestKeyFrame(SessionHandle handle, StreamID streamID = DEFAULT_STREAM);

        // -- Internal: called by WebRTCServerSessionImpl --
        //   Routes every distinct rtpgccbwe estimated-bitrate value through
        //   the WebRTC direct-estimate entry point. It applies only the local
        //   product floor/session ceiling, then requests a bitrate-only NVENC
        //   reconfiguration (no forceIDR / resetEncoder).
        void RequestBitrateChange(SessionHandle handle, int64_t bitrate,
                                  StreamID streamID = DEFAULT_STREAM);

        // -- Internal: called by SignalingHandler --

        // A live player keeps the seat. When the table is full, the newcomer is
        // admitted only if it is the same player coming back (same clientID, or
        // authorized) or if the occupant is dead. Otherwise returns nullptr with
        // *busy set.
        struct ClientRequest
        {
            std::string clientID;
            bool        authorized = false;  // verified ticket, or the authenticated gateway
            bool        hdr10 = false;       // HDR screen and a Main10 HEVC decoder
            webapp::Picture limit;           // from the pass; zeros = the server's own limits
            webapp::Picture start;           // zeros = leave the picture as it is
            bool        game = false;        // the session is for a game and ends without one
        };
        WebRTCServerSessionImpl::Ptr CreateSession(const ClientRequest& request, bool* busy = nullptr);
        // The connected player whose session is for a game (ClientRequest::game), or "".
        std::string GetGameClientID() const;
        void DestroySession(WebRTCServerSessionImpl::Ptr session);
        // Drop the seat immediately so a reconnect is not refused while
        // GStreamer teardown of the previous session is still running.
        void ReleaseSessionSeat(SessionHandle handle);
        WebRTCServerSessionImpl::Ptr GetSession(SessionHandle handle);

        // -- NVCF-pattern health check --
        bool IsReady() const noexcept { return m_ready.load(); }

        // -- NVCF session REST API (streaming-functions.html 1:1) --
        // POST /v1/streaming/creds: the orchestrator injects per-session STUN/TURN
        // access details + credentials. We cache them on m_params so the next
        // CreateSession()/BuildSessionParams() applies them to webrtcbin
        // (stun-server / add-turn-server) and the ICE transport policy. Per the
        // NVCF doc, the streaming app "should accept the access details and
        // credentials for STUN server and keep it cached in the memory of the
        // streaming application." Empty arguments are ignored (partial updates ok).
        // iceTransportPolicy: "all" | "relay" | "nohost" ("" = leave unchanged).
        // Returns false only on a hard error (transport not initialised).
        bool ApplyStreamingCreds(const std::string& stunUrl,
                                 const std::string& turnUrl,
                                 const std::string& turnUsername,
                                 const std::string& turnCredential,
                                 const std::string& iceTransportPolicy);

        // POST /v1/streaming/endsession: end-of-session lifecycle hook. Disconnects
        // every active session and, when ExitAfterDisconnect is set, lets the
        // single-session container drain so the orchestrator can recycle it.
        void EndStreamingSession();

        // -- Raw PCM audio feed for WebRTC audio track --
        void PushRawAudioToSessions(const int16_t* pcmData, size_t sampleCount,
                                     uint32_t sampleRate, uint32_t channels);
        void PushRawAudioToSessionsFloat(const float* pcmFloat, size_t sampleCount,
                                          uint32_t sampleRate, uint32_t channels);

        // -- Broadcast binary message to all sessions via Control DataChannel --
        void BroadcastControlMessage(const uint8_t* data, size_t size);

        // -- ABR telemetry/direct-estimate policy access --
        nsdk::video::ABREngine* GetABREngine() { return m_abrEngine.get(); }

        // -- QoS metrics (Prometheus text format) --
        // Latest rendered metrics from the QoS exporter, or an empty string when
        // monitoring is disabled / not yet sampled. Served at GET /metrics.
        std::string GetPrometheusMetrics() const
        {
            return m_metricsExporter ? m_metricsExporter->GetMetricsText() : std::string();
        }

        // -- RTT measurement callback (for LatencyBudgetController) --
        using RttCallback = std::function<void(int64_t rttUs)>;
        void SetRttCallback(RttCallback cb) { std::lock_guard<std::recursive_mutex> lock(m_sessionMutex); m_rttCallback = std::move(cb); }
        RttCallback GetRttCallback() const { std::lock_guard<std::recursive_mutex> lock(m_sessionMutex); return m_rttCallback; }

    private:
        SessionHandle AllocateSessionHandle();
        // Builds per-session GStreamer webrtcbin config (STUN/TURN/codec/bitrate)
        // from the WebRTC init params (replaces libdatachannel's rtc::Configuration).
        WebRTCSessionParams BuildSessionParams(bool hdr10) const;

    private:
        // Configuration
        WebRTCServerInitParams              m_params;
        std::atomic<bool>                   m_running{false};
        std::atomic<bool>                   m_ready{false};

        // Callbacks (from ServerInitParameters)
        ConnectionManagerCallback*          m_cmCallback    = nullptr;
        VideoSenderCallback*                m_vsCallback    = nullptr;
        VideoStatsCallback*                 m_statsCallback = nullptr;
        AudioSenderCallback*                m_asCallback    = nullptr;
        InputControllerCallback*            m_icCallback    = nullptr;
        ApplicationCallback*                m_appCallback   = nullptr;

        // Active sessions
        mutable std::recursive_mutex        m_sessionMutex;
        std::map<SessionHandle, WebRTCServerSessionImpl::Ptr> m_sessions;
        std::atomic<int64_t>                m_nextSessionHandle{1};

        // Current stream resolution (for resize tracking)
        struct StreamResolution
        {
            std::atomic<int32_t>    width{1920};
            std::atomic<int32_t>    height{1080};
        };
        StreamResolution                    m_streamResolution;

        // Signaling server (WebSocket SDP/ICE exchange)
        std::unique_ptr<SignalingHandler>    m_signalingHandler;

#ifdef NSDK_HAS_CENTRAL_SIGNALING
        // Production signaling: worker-initiated outbound WSS to the regional
        // gateway. The embedded handler remains alive for health/metrics/control
        // only; its WebSocket upgrade is locked behind the private control token.
        std::unique_ptr<CentralizedSignalingClient> m_centralSignaling;
        WebRTCServerSessionImpl::Ptr                m_gatewaySession;
#endif

        // Control/health server thread (NVCF pattern)
        std::thread                         m_controlServerThread;

        // Reusable frame buffer for SendVideoFrame hot path
        mutable std::vector<uint8_t>        m_frameBuffer;

        // ABR Engine -- WebRTC direct-estimate policy bounds and telemetry.
        // Its legacy statistics controller is disabled for this transport.
        std::unique_ptr<nsdk::video::ABREngine> m_abrEngine;
        int64_t                                 m_lastMeteredFrameSeq = -1;  // encoder output thread only

        // QoS metrics exporter -- VIOS-derived observability (Prometheus text).
        // Samples the ABR telemetry snapshot on the configured cadence; served
        // via the signaling handler's GET /metrics route.
        std::unique_ptr<nsdk::util::QoSMetricsExporter> m_metricsExporter;
        // Most-recently-connected session handle. The direct-estimate
        // reconfigure callback carries no handle, so this supplies the active
        // session to OnBitrateChangeReceiverRequest in the single-session pod.
        std::atomic<SessionHandle>          m_primarySessionHandle{0};

        // Stats collection timer
        std::thread                         m_statsThread;
        std::atomic<bool>                   m_statsRunning{false};

        // Cached video init block (SPS/PPS) for late-joining clients
        // Guarded because encoding updates it while signaling reads it to
        // create a new WebRTC session and to bootstrap the first IDR.
        mutable std::mutex                 m_videoInitMutex;
        // Index 1 is HEVC, 0 any other codec: an HDR10 session switches the shared
        // encoder, and the next SDR offer still needs the SDR parameter sets.
        std::vector<uint8_t>                m_videoInitBlock[2];
        // Codec of the frames the encoder produces now. A session only receives
        // frames in the codec it negotiated.
        std::atomic<bool>                   m_encoderIsHevc{false};
        InitID                              m_videoInitId = INVALID_INIT_ID;

        // RTT measurement callback (fed to LatencyBudgetController)
        RttCallback                         m_rttCallback;
    };

} // namespace nsdk::transport_webrtc

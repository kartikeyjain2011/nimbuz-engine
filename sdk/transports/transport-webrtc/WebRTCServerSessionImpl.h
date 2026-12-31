// SPDX-License-Identifier: GPL-3.0-only
// Parts of this file come from Sunshine (https://github.com/LizardByte/Sunshine),
// Copyright (c) LizardByte and the Sunshine contributors, GPL-3.0-only.
// Changed for the Nimbuz streaming engine by NimbusPlay, 2025-2026.
// This notice goes before any other licence note in this file.

/*
 * NimbusStream SDK -- WebRTC Server Session (GStreamer webrtcbin)
 *
 * AMD reference: transport-amd/ServerSessionImpl.h
 * NVIDIA reference: Omniverse StreamSDK SessionHandler
 *
 * Enterprise WebRTC engine built on GStreamer `webrtcbin` (gst-plugins-bad),
 * replacing libdatachannel. One GstPipeline + one webrtcbin per client.
 *
 * Verified against official GStreamer documentation:
 *   - webrtcbin element (gstreamer.freedesktop.org/documentation/webrtc/)
 *       signals:  create-offer / create-answer / set-local-description /
 *                 set-remote-description / add-ice-candidate /
 *                 create-data-channel / on-ice-candidate / on-data-channel
 *       props:    stun-server / turn-server / connection-state /
 *                 ice-transport-policy / bundle-policy / latency
 *       action:   add-turn-server
 *   - GstWebRTCDataChannel (webrtclib/gstwebrtc-datachannel.html)
 *       methods:  gst_webrtc_data_channel_send_data_full / send_string_full
 *       signals:  on-open / on-message-data / on-message-string / on-close
 *
 * It handles:
 *   - SDP offer/answer exchange via webrtcbin "create-offer"/"create-answer"
 *     and "set-local-description"/"set-remote-description" (GstPromise-driven,
 *     synchronously bridged for the signaling layer).
 *   - ICE candidate exchange via "on-ice-candidate"/"add-ice-candidate".
 *   - Video send chain: appsrc -> h264parse/h265parse -> rtph264pay/rtph265pay
 *     -> webrtcbin. Pre-encoded NALUs from NVENC are pushed via gst_app_src.
 *   - Audio send chain: appsrc(raw S16LE) -> audioconvert -> audioresample
 *     -> opusenc -> rtpopuspay -> webrtcbin. (GStreamer performs Opus encode;
 *     the live server path is PushRawAudioToSessions -> PushAudioPCM.)
 *   - DataChannels (pre-negotiated, fixed IDs 0/1) for service messages and
 *     HID input, both reliable and ordered, via webrtcbin "create-data-channel".
 *
 * Namespace: nsdk::transport_webrtc
 * MIT License -- Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "../transport-common/ServerTransport.h"

#include <gst/gst.h>
#include <glib.h>

#include <string>
#include <vector>
#include <memory>
#include <mutex>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <thread>
#include <cstdint>

namespace nsdk::transport_webrtc
{
    using namespace nsdk::transport_common;

    // Forward declarations
    class WebRTCServerTransportImpl;

    // =========================================================================
    // WebRTCSessionParams
    //
    // Per-session WebRTC configuration derived from WebRTCServerInitParams by
    // the transport (replaces libdatachannel's rtc::Configuration). Carries the
    // ICE configuration plus media negotiation parameters the GStreamer pipeline
    // needs at construction time.
    // =========================================================================
    struct WebRTCSessionParams
    {
        // ICE -- webrtcbin URI formats (verified, webrtcbin properties doc):
        //   STUN: "stun://hostname:port"
        //   TURN: "turn(s)://username:password@host:port"
        std::string                 stunServer;     // empty -> public default
        std::vector<std::string>    turnServers;    // zero or more relays
        bool                        relayOnly = false;

        // Media
        std::string                 videoCodec = "H264";   // H264 | H265/HEVC
        bool                        hdr10 = false;         // HEVC Main10, BT.2020 PQ
        uint32_t                    targetBitrate = 10000000;
        float                       targetFps = 60.0f;
        // Cached Annex-B codec initialization block (H.264 SPS/PPS or H.265
        // VPS/SPS/PPS) copied by the transport before the session is created.
        // It lets the initial SDP advertise the encoder's real format instead
        // of relying on a media buffer that cannot be sent until ICE connects.
        std::vector<uint8_t>        videoInitBlock;

        // ICE host-candidate port range -- applied to the ice-agent via the
        // webrtcbin "min-rtp-port"/"max-rtp-port" GstWebRTCICE properties so
        // host candidates use a fixed, NAT-forwardable UDP range.
        uint16_t                    minMediaPort = 0;       // 0 -> leave default
        uint16_t                    maxMediaPort = 0;
        // Public IP advertised as an ICE host candidate (GstWebRTCICE
        // "add-local-ip-address" action signal). Empty -> auto-discover.
        std::string                 publicIp;
        // External UDP port the host candidate is reachable on when it differs
        // from the local bind port (Kubernetes NodePort remap). 0 -> keep port.
        uint16_t                    publicPort = 0;
    };

    class WebRTCServerSessionImpl
    {
    public:
        typedef std::shared_ptr<WebRTCServerSessionImpl> Ptr;

        WebRTCServerSessionImpl(
            SessionHandle handle,
            WebRTCServerTransportImpl* transport,
            const WebRTCSessionParams& params);

        ~WebRTCServerSessionImpl();

        // -- Public IP for ICE candidate rewriting --
        void SetPublicIp(const std::string& ip) noexcept { m_publicIp = ip; }
        void SetPublicPort(uint16_t port) noexcept { m_publicPort = port; }

        // -- Session identity --
        SessionHandle GetHandle() const noexcept { return m_handle; }
        bool IsConnected() const noexcept { return m_connected.load(); }
        bool CarriesHevc() const noexcept { return m_carriesHevc; }
        bool IsHdr10() const noexcept { return m_params.hdr10; }

        // rtpgccbwe's bounds and starting estimate. The encoder starts there too.
        static constexpr uint32_t kMinBitrateBps = 1500000;
        uint32_t MaxBitrateBps() const noexcept
        {
            return (std::max)(kMinBitrateBps, m_params.targetBitrate ? m_params.targetBitrate : 10000000u);
        }
        uint32_t StartBitrateBps() const noexcept { return (std::min)(MaxBitrateBps(), 8000000u); }
        // What the estimator may reach while the player has set no limit: what the
        // picture is worth, once its size is known.
        uint32_t AutoBitrateBps() const noexcept
        {
            const uint32_t picture = m_pictureCeilingBps.load();
            return picture ? std::clamp(picture, kMinBitrateBps, MaxBitrateBps()) : MaxBitrateBps();
        }

        // No media and none expected: ICE failed, the session is closing, or it
        // never connected within the limit. Its seat may be given away.
        bool IsAbandoned() const noexcept
        {
            return !m_connected.load() &&
                (m_failed.load() || m_closed.load() ||
                 std::chrono::steady_clock::now() - m_createdAt > std::chrono::seconds(20));
        }
        bool TryMarkDisconnectNotified() noexcept
        {
            bool expected = false;
            return m_disconnectNotified.compare_exchange_strong(expected, true);
        }

        // -- Pipeline readiness --
        // False when BuildPipeline() failed in the constructor. A session in
        // that state can never produce an offer or carry media, so the transport
        // must refuse it instead of registering a slot that will never work.
        bool IsPipelineReady() const noexcept { return m_pipelineReady.load(); }

        // -- Signaling (called by SignalingHandler) --
        bool SetRemoteDescription(const std::string& sdpType, const std::string& sdp);
        bool AddIceCandidate(const std::string& candidate, const std::string& sdpMid, int sdpMLineIndex);
        std::string CreateAnswer();
        std::string GetLocalOffer(); // Server-offers pattern: generate + set the offer

        // -- Send video frame (pre-encoded H.264/HEVC NALUs from NVENC) --
        bool SendVideoFrame(const uint8_t* encodedData, size_t dataSize,
                            bool isKeyFrame, int64_t pts, uint64_t frameNumber,
                            int32_t width, int32_t height);

        // Install the encoder's cached Annex-B initialization block on the
        // video transceiver before the first offer. This lets SDP advertise
        // the exact H.264 profile/level and SPS/PPS rather than relying on a
        // video frame that cannot be sent until ICE connects.
        bool SetVideoOfferInitBlock(const uint8_t* initData, size_t initSize);

        // -- Send audio (pre-encoded Opus -- compatibility path) --
        bool SendAudioBuffer(const uint8_t* encodedData, size_t dataSize,
                             int64_t pts, uint64_t sequenceNumber);

        // -- Send data via DataChannel --
        bool SendServiceMessage(const void* data, size_t size);
        bool SendInputResponse(const void* data, size_t size);
        void SendGamepadRumble(const nsdk::ctls::svr::GamepadRumbleMessage& message);

        // -- Live frame-rate switch: 0xC9 FRAMERATE_STATE on the control channel --
        bool SendFramerateState(const FramerateSwitchState& state);
        // -- Live resolution switch: 0xC7 RESOLUTION_STATE on the control channel --
        bool SendResolutionState(const ResolutionSwitchState& state);
        bool SendVideoModeState(const VideoModeState& state);
        // Unsolicited: a size change can lower or restore the frame rate.
        void PushFramerateState();

        // -- Cursor --
        bool SendCursorUpdate(const void* data, size_t size);

        // -- Close --
        void Close();

        // -- Stats --
        void CollectStats();

        // -- Push raw audio PCM (Opus-encoded by the GStreamer pipeline) --
        void PushAudioPCM(const int16_t* pcmData, size_t sampleCount,
                          uint32_t sampleRate, uint32_t channels, int64_t pts);

        // -- Input processing (public for signaling fallback path) --
        void ProcessInputMessage(const uint8_t* data, size_t size);

        // -- ICE candidate callback --
        void SetIceCandidateCallback(
            std::function<void(const std::string&, const std::string&, int)> cb)
        {
            m_onIceCandidate = std::move(cb);
        }

        void SetClientID(const std::string& id) { m_clientID = id; }
        const std::string& GetClientID() const { return m_clientID; }
        void SetForGame(bool forGame) noexcept { m_forGame = forGame; }   // before it connects
        bool IsForGame() const noexcept { return m_forGame; }

    private:
        bool BuildPipeline();
        bool SetupVideoChain();
        bool SetupAudioChain();
        void SetupDataChannels();
        void ApplyIceConfig();
        // Enables NACK-based RTP retransmission (RTX) on every webrtcbin
        // transceiver so lost packets are retransmitted instead of stalling the
        // decoder until the next (rate-limited) keyframe. Must run after the
        // media chains are linked (transceivers exist) and BEFORE create-offer so
        // the SDP advertises a=rtcp-fb nack + the rtx apt/rtpmap lines.
        void ConfigureTransceiverLossRecovery();
        bool EnsureAudioCaps(uint32_t sampleRate, uint32_t channels);
        // Channels, FEC and bitrate as the browser's Opus fmtp asks (RFC 7587).
        // Must run before media can flow.
        void ApplyOpusReceiverPrefs(const std::string& remoteSdp);

        // -- Lifetime-safe access to the media sources --
        //
        // Capture/encode runs on its own thread and pushes buffers continuously,
        // while Close() can tear the pipeline down at any moment from the
        // signaling or shutdown thread. Reading the raw appsrc pointer across
        // that boundary is a use-after-free: the pointer can be nulled and the
        // element freed between the null check and the push.
        //
        // These return a REFFED element (or nullptr) taken under m_mediaMutex,
        // so the element stays alive for the duration of the push even if Close()
        // runs concurrently. The caller must gst_object_unref() the result.
        // gst_app_src_push_buffer() itself is thread-safe, so the push happens
        // outside the lock and adds no latency to the capture path.
        GstElement* AcquireVideoSrc();
        GstElement* AcquireAudioSrc();

        // Reffed webrtcbin for signal emission from non-GLib threads. Same
        // rationale as the appsrc accessors.
        GstElement* AcquireWebrtcBin();

        // Reffed DataChannel (or nullptr); the caller must g_object_unref() it.
        // Application threads send while Close() releases the channels.
        GObject* AcquireChannel(GObject* const& channel);
        bool SendOnChannel(GObject* const& channel, const std::atomic<bool>& open,
                           const void* data, size_t size);

        void ProcessBinaryInputMessage(const uint8_t* data, size_t size);
        void ProcessInputStateMessage(const uint8_t* data, size_t size);
        void ProcessJsonInputMessage(const uint8_t* data, size_t size);
        void ProcessServiceMessage(const uint8_t* data, size_t size);
        void HandleFramerateRequest(const uint8_t* data, size_t size);
        void HandleResolutionRequest(const uint8_t* data, size_t size);
        void HandleVideoModeRequest(const uint8_t* data, size_t size);
        void HandleBitrateRequest(const uint8_t* data, size_t size);
        bool SendVideoModes();
        bool SendBitrateState(ResolutionSwitchResult result, uint32_t sequence);
        void SetEstimatorMaximum(uint32_t bps);
        void ResetGamepadStateLocked(uint8_t slot) noexcept;
        void ReleaseGamepadLeases() noexcept;
        nsdk::ctls::svr::ControllerAttachmentResponse AttachGamepad(
            const nsdk::ctls::svr::ControllerAttachmentRequest& request);
        bool SendGamepadAttachmentResponse(
            const nsdk::ctls::svr::ControllerAttachmentResponse& response);

        void OnConnectionStateChanged();
        void OnDisconnectGraceExpired(uint32_t epoch);
        void StartHousekeeping();
        void Housekeep();
        void HandleIncomingIceCandidate(unsigned mlineIndex, const char* candidate);
        static std::string RewriteHostCandidate(const std::string& candidate,
                                                const std::string& publicIp,
                                                uint16_t publicPort,
                                                uint16_t minMediaPort);
        void AttachDataChannel(GObject* channel, bool isService);

        // -- Static GLib/GStreamer signal trampolines --
        static void OnIceCandidateTrampoline(GstElement* webrtc, guint mlineIndex,
                                             gchar* candidate, gpointer userData);
        static void OnConnectionStateTrampoline(GstElement* webrtc, GParamSpec* pspec,
                                                 gpointer userData);
        static void OnDataChannelOpenTrampoline(GObject* channel, gpointer userData);
        static void OnServiceMessageTrampoline(GObject* channel, GBytes* bytes, gpointer userData);
        static void OnInputMessageDataTrampoline(GObject* channel, GBytes* bytes, gpointer userData);
        static void OnInputMessageStringTrampoline(GObject* channel, gchar* str, gpointer userData);
        static void OnInputStateMessageTrampoline(GObject* channel, GBytes* bytes, gpointer userData);
        static gboolean OnBusMessageTrampoline(GstBus* bus, GstMessage* msg, gpointer userData);
        // GstQueue "overrun" — fires when the handoff queue to webrtcbin reaches
        // a configured maximum. The queue is deliberately non-leaky, so an
        // overrun means it is about to back-pressure the payloader rather than
        // silently discard RTP fragments. Logging it is the only direct evidence
        // that the appsrc access-unit shedding below it is doing its job.
        static void OnVideoQueueOverrunTrampoline(GstElement* queue, gpointer userData);

        // Pad probe that catches the upstream "GstForceKeyUnit" event webrtcbin
        // emits when the browser sends RTCP PLI/FIR. This is the WebRTC-native
        // 1:1 of Sunshine's IDX_REQUEST_IDR_FRAME control packet -> idr_events.
        static GstPadProbeReturn OnForceKeyUnitProbe(GstPad* pad, GstPadProbeInfo* info, gpointer userData);

        // ── Google Congestion Control (rtpgccbwe) wiring ──
        // webrtcbin "request-aux-sender" returns a GstElement that webrtcbin
        // inserts between RTPBin and TransportBin. Returning rtpgccbwe enables
        // sender-side bandwidth estimation from TWCC RTCP feedback (RFC 8888).
        // The estimated-bitrate notify forwards the new estimate to NVENC via
        // the existing OnBitrateChangeReceiverRequest -> NvEncReconfigureEncoder
        // path (NVENC PG v13.0 §8.4 -- bitrate change does NOT need forceIDR).
        // Verified against:
        //   - rtpgccbwe docs: gstreamer.freedesktop.org/documentation/rsrtp/
        //     rtpgccbwe.html ("connect to rtpgccbwe::notify::estimated-bitrate")
        //   - webrtcbin docs: request-aux-sender (Since: 1.22)
        static GstElement* OnRequestAuxSenderTrampoline(GstElement* webrtc,
                                                         GObject* dtlsTransport,
                                                         gpointer userData);
        static void OnEstimatedBitrateTrampoline(GObject* gccElem,
                                                  GParamSpec* pspec,
                                                  gpointer userData);

    private:
        SessionHandle                   m_handle;
        WebRTCServerTransportImpl*      m_transport;
        WebRTCSessionParams             m_params;
        std::string                     m_publicIp;
        uint16_t                        m_publicPort = 0;
        std::atomic<bool>               m_connected{false};
        std::atomic<bool>               m_closed{false};
        std::atomic<bool>               m_failed{false};
        bool                            m_carriesHevc = false;  // set in the constructor
        // Bumped on every peer state change; a pending disconnect timer only
        // fires if the state has not moved since it was armed.
        std::atomic<uint32_t>           m_stateEpoch{0};
        const std::chrono::steady_clock::time_point m_createdAt = std::chrono::steady_clock::now();
        std::atomic<bool>               m_pipelineReady{false};
        std::atomic<bool>               m_disconnectNotified{false};
        mutable std::recursive_mutex    m_mutex;

        // Guards ONLY the pipeline element pointers below. Deliberately separate
        // from m_mutex: the media path must never contend with (or block on) an
        // SDP exchange, and SDP work must never be able to stall capture.
        mutable std::mutex              m_mediaMutex;

        // Held across every SDP exchange and by Close(). webrtcbin drops queued
        // operations when it stops, and a GstPromise dropped that way is never
        // replied to, so stopping it mid-exchange would block the waiter forever.
        std::mutex                      m_negotiationMutex;

        // -- GLib main context + loop (required for gst_bus_add_watch and
        //    webrtcbin's internal GLib machinery to dispatch events).
        //    Per official GStreamer docs: bus watches need a running GMainLoop.
        //    One context/loop per pipeline, on a dedicated thread. --
        GMainContext*                   m_glibContext   = nullptr;
        GMainLoop*                      m_glibLoop      = nullptr;
        std::thread                     m_glibThread;

        // -- GStreamer pipeline --
        GstElement*                     m_pipeline      = nullptr;  // GstPipeline
        GstElement*                     m_webrtcbin     = nullptr;  // webrtcbin
        GstElement*                     m_videoAppSrc   = nullptr;  // appsrc (H.264/HEVC NALUs)
        GstElement*                     m_audioAppSrc   = nullptr;  // appsrc (raw S16LE PCM)
        // Request pads are explicitly created with RTP codec preferences before
        // SDP generation. Keep our returned references so Close() can release
        // them before tearing down webrtcbin.
        GstPad*                         m_videoWebrtcSinkPad = nullptr;
        GstPad*                         m_audioWebrtcSinkPad = nullptr;
        guint                           m_busWatchId    = 0;

        // -- DataChannels (GstWebRTCDataChannel*) --
        GObject*                        m_serviceChannel = nullptr; // reliable, ordered (id 0)
        GObject*                        m_inputChannel   = nullptr; // reliable, ordered (id 1)
        GObject*                        m_inputStateChannel = nullptr; // reliable, unordered (announced in-band)
        std::atomic<bool>               m_serviceOpen{false};
        std::atomic<bool>               m_inputOpen{false};
        std::atomic<bool>               m_inputStateOpen{false};
        // The browser emits a compact receive-side sample every second. Keep
        // its log cadence low enough for a production stream while retaining
        // end-to-end evidence when a player reports flicker or freezes.
        std::atomic<int64_t>            m_lastClientTelemetryLogUs{0};
        bool                            m_forGame = false;
        uint32_t                        m_housekeepingTicks = 0;   // GLib loop only
        // Highest frame-rate request sequence acted on; requests must increase.
        std::atomic<uint32_t>           m_lastFramerateSequence{0};
        // Same rule for resolution requests.
        std::atomic<uint32_t>           m_lastResolutionSequence{0};
        std::atomic<uint32_t>           m_lastVideoModeSequence{0};
        std::atomic<uint32_t>           m_lastBitrateSequence{0};
        // Player's bitrate limit in kbps, 0 = automatic (the session maximum).
        std::atomic<uint32_t>           m_bitrateLimitKbps{0};
        std::atomic<uint32_t>           m_pictureCeilingBps{0};     // 0 = size not known yet

        // Times the non-leaky handoff queue to webrtcbin hit its byte bound.
        // Non-zero means the payloader was back-pressured; it should stay 0.
        std::atomic<uint64_t>           m_videoQueueOverruns{0};

        // -- Per-gamepad analog-stick accumulator. The browser sends each axis
        //    as a separate scalar (W3C Gamepad axes 0=LX,1=LY,2=RX,3=RY) but the
        //    Nimbus gamepad dispatcher (GameController::ProcessInputEvent) consumes
        //    PAIRED stick values (Float2D) on "/in/js/l/val" / "/in/js/r/val".
        //    We accumulate the latest per-axis value here and emit the pair. --
        static constexpr int            kMaxGamepads = 4;
        static constexpr int            kGamepadButtons = 18;
        mutable std::mutex              m_gamepadMutex;
        float                           m_GamepadAxes[kMaxGamepads][4] = {};
        bool                            m_GamepadButtons[kMaxGamepads][kGamepadButtons] = {};
        // New protocol input is accepted only after an acknowledged lease.
        // Legacy clients are admitted solely through the explicit legacy policy.
        bool                            m_GamepadConnected[kMaxGamepads] = {};
        bool                            m_GamepadLegacy[kMaxGamepads] = {};
        uint32_t                        m_GamepadGeneration[kMaxGamepads] = {};
        // The session has ended for controllers; nothing may attach any more.
        std::atomic<bool>               m_gamepadsReleased{false};

        // -- Audio appsrc negotiation / clock state --
        // Caps are installed before offer generation and one silent 20 ms
        // buffer is primed before create-offer so webrtcbin advertises an
        // active audio m-line instead of rejecting it with port 0.
        std::atomic<bool>               m_audioCapsSet{false};
        std::atomic<bool>               m_audioOfferPrimed{false};
        uint32_t                        m_audioRate     = 48000;
        uint32_t                        m_audioChannels = 2;

        // -- Media timestamp bases (first PTS, microseconds) --
        std::atomic<bool>               m_videoTsBaseSet{false};
        int64_t                         m_videoTsBase   = 0;
        std::atomic<int64_t>            m_lastVideoRelUs{0};
        std::atomic<bool>               m_audioTsBaseSet{false};
        int64_t                         m_audioTsBase   = 0;

        // Client ID
        std::string                     m_clientID;

        // ICE candidate callback
        std::function<void(const std::string& candidate, const std::string& sdpMid, int sdpMLineIndex)>
            m_onIceCandidate;
    };

} // namespace nsdk::transport_webrtc

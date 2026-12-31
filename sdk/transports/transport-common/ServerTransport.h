/*
 * NimbusStream SDK — Server Transport Interface
 *
 * File #002
 * AMD reference: sdk/transports/transport-common/ServerTransport.h
 * Namespace: nsdk::transport_common (AMD: ssdk::transport_common)
 *
 * AMD's ServerTransport.h defines:
 *   - ServerTransport class inheriting Transport
 *   - NETWORK_TYPE enum (UDP, TCP)
 *   - 8 nested callback interfaces:
 *     ConnectionManagerCallback (discovery/connect/subscribe/disconnect)
 *     VideoSenderCallback (subscribe/unsubscribe/ready/forceUpdate/requestInit/bitrate/fps/res)
 *     VideoStatsCallback (stats struct with latencies, Stats struct)
 *     VideoReceiverCallback (OnVideoInit, OnVideoFrame)
 *     AudioSenderCallback (subscribe/unsubscribe/ready/requestInit)
 *     AudioReceiverCallback (OnAudioInit, OnAudioBuffer)
 *     InputControllerCallback (enable/disable/event/pose)
 *     ApplicationCallback (OnAppMessage)
 *   - ServerInitParameters (callback setters, video/audio stream lists)
 *   - Pure virtual methods: Start, Shutdown, session management, send video/audio/controller/cursor/app
 *
 * NimbusStream changes:
 *   - ssdk::ctls::CtlEvent → nsdk::NCtlEvent (std::variant-based)
 *   - amf::AMFVariant → nsdk::NVariant (std::variant)
 *   - amf::AMF_VARIANT_TYPE → not needed (std::variant is self-describing)
 *   - amf::AMF_AUDIO_FORMAT → nsdk::NAudioFormat
 *   - AMFSize → NSize, AMFRect → NRect
 *   - amf_pts → npts
 *   - AMF_RESULT → Result enum (from Transport.h)
 *   - Same class hierarchy, same callback structure, same pure virtual methods
 *   - Added: WebRTC-specific disconnect reasons (ICE_FAILURE, DTLS_FAILURE)
 *   - Added: WebRTC stats fields (jitter, packet loss, RTT, NACK/PLI/FIR counts)
 *
 * GPU: NVIDIA (NvFBC + NVENC + NVDEC + CUDA)
 * Transport: WebRTC (libwebrtc) + WebSocket + QUIC
 *
 * MIT License
 * Copyright (c) 2025 NimbusPlay. All rights reserved.
 */

#pragma once

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
#endif

#include "Transport.h"
#include "../../controllers/server/ControllerAttachment.h"

#include <cstdint>
#include <functional>
#include <vector>

namespace nsdk::transport_common
{
    // =========================================================================
    // Live frame-rate switching (control DataChannel: 0xC8 request, 0xC9 state)
    //
    // Result values are shared with the resolution exchange (0xC6/0xC7) in
    // frontend/web-app/lib/streamQuality.ts: below 64 something was applied,
    // 64 and above nothing changed.
    // =========================================================================
    enum class FramerateSwitchResult : uint8_t
    {
        APPLIED              = 1,
        CLAMPED              = 2,   // outside [minimum, ceiling]; the nearest bound was applied
        UNCHANGED            = 3,   // already at that rate, or an unsolicited state push
        REJECTED_UNSUPPORTED = 64,
        REJECTED_BUSY        = 65,
        REJECTED_STALE       = 66,
        REJECTED_PROTOCOL    = 67,
        REJECTED_FAILED      = 68,
    };

    struct FramerateSwitchState
    {
        FramerateSwitchResult result = FramerateSwitchResult::UNCHANGED;
        uint16_t requested = 0;   // target in force after clamping
        uint16_t active    = 0;   // capture pacing and encoder rate now
        uint16_t ceiling   = 0;   // highest rate this session may switch to
        uint16_t displayHz = 0;   // capture display refresh, 0 = unknown
        uint32_t sequence  = 0;   // request answered, 0 = unsolicited push
    };

    using FramerateSwitchReply = std::function<void(const FramerateSwitchState&)>;

    // =========================================================================
    // Live resolution switching (control DataChannel: 0xC6 request, 0xC7 state)
    //
    // Codes are the ladder rank shared with frontend/web-app/lib/streamQuality.ts
    // (ResolutionCode) and NimbusSvc kResolutionTokens[]. Results reuse the
    // frame-rate values.
    // =========================================================================
    enum class ResolutionCode : uint8_t
    {
        R720P  = 0,
        R1080P = 1,
        R1440P = 2,
        R2160P = 3,
    };
    constexpr uint8_t kResolutionCodeCount = 4;

    using ResolutionSwitchResult = FramerateSwitchResult;

    struct ResolutionSwitchState
    {
        ResolutionSwitchResult result = ResolutionSwitchResult::UNCHANGED;
        uint8_t  requested = 0;   // ResolutionCode in force after clamping
        uint8_t  active    = 0;   // ResolutionCode capture and NVENC run at
        uint8_t  ceiling   = 0;   // highest ResolutionCode this session may pick
        uint32_t sequence  = 0;   // request answered, 0 = unsolicited push
    };

    using ResolutionSwitchReply = std::function<void(const ResolutionSwitchState&)>;

    // =========================================================================
    // Any-size picture switching (control DataChannel: 0xCB request, 0xCC state,
    // 0xCF mode list). Same switch as 0xC6 but in pixels, so ultrawide, 16:10
    // and phone-shaped screens can be filled. Results reuse the values above;
    // CLAMPED means the closest usable size was applied.
    // =========================================================================
    struct VideoModeState
    {
        ResolutionSwitchResult result = ResolutionSwitchResult::UNCHANGED;
        uint16_t requestedWidth  = 0;   // size chosen for the request
        uint16_t requestedHeight = 0;
        uint16_t activeWidth     = 0;   // size capture and NVENC run at
        uint16_t activeHeight    = 0;
        uint32_t sequence        = 0;   // request answered, 0 = unsolicited push
    };

    struct VideoModeInfo
    {
        uint16_t width  = 0;
        uint16_t height = 0;
        std::vector<uint16_t> fps = {}; // frame rates this size shows evenly, lowest first
    };

    using VideoModeReply = std::function<void(const VideoModeState&)>;

    // =========================================================================
    // Player bitrate limit (control DataChannel: 0xCD request, 0xCE state).
    // The limit bounds congestion control; it never raises the session maximum.
    // =========================================================================
    struct BitrateLimitState
    {
        ResolutionSwitchResult result = ResolutionSwitchResult::UNCHANGED;
        uint32_t limitKbps   = 0;       // player's limit in force, 0 = automatic
        uint32_t targetKbps  = 0;       // encoder target now
        uint32_t minimumKbps = 0;
        uint32_t maximumKbps = 0;       // session maximum
        uint32_t sequence    = 0;
    };

    // =========================================================================
    // ServerTransport — pure virtual server-side transport interface
    //
    // AMD: ssdk::transport_common::ServerTransport
    //   - Inherits Transport
    //   - All concrete server transports (WebRTC, WebSocket, QUIC) implement this
    //   - 8 callback interfaces for application notifications
    //   - ServerInitParameters for configuration
    //   - Pure virtual methods for lifecycle, session, video, audio, input, cursor
    // =========================================================================

    class ServerTransport : public Transport
    {
    public:
        typedef std::shared_ptr<ServerTransport>    Ptr;

        // AMD has NETWORK_TYPE (UDP, TCP). We keep it for compatibility but
        // our primary transport is WebRTC (which uses ICE for UDP/TCP selection).
        enum class NETWORK_TYPE
        {
            NETWORK_UDP = 0,
            NETWORK_TCP = 1,
            NETWORK_WEBRTC = 2      // NimbusStream addition: WebRTC (ICE-negotiated)
        };

        // -----------------------------------------------------------------
        // ConnectionManagerCallback
        //
        // AMD: All server applications must implement this interface.
        // Called for discovery requests, connection requests, subscription
        // notifications, and disconnection events.
        // -----------------------------------------------------------------

        class ConnectionManagerCallback
        {
        public:
            enum class ClientRole
            {
                CONTROLLER,     //  Client can send and receive events from input devices
                VIEWER          //  Client is a passive viewer, not sending any input events
            };

            enum class ClientAction
            {
                REFUSE,
                ACCEPT
            };

            enum class DisconnectReason
            {
                CLIENT_DISCONNECTED,
                TIMEOUT,
                ICE_FAILURE,            // NimbusStream: WebRTC ICE connectivity check failed
                DTLS_FAILURE            // NimbusStream: DTLS handshake failed
            };

        public:
            virtual ClientAction OnDiscoveryRequest(const char* clientID) = 0;
            virtual ClientAction OnConnectionRequest(SessionHandle session, const char* clientID, ClientRole role) = 0;
            virtual void OnClientSubscribed(SessionHandle session) = 0;
            virtual void OnClientDisconnected(SessionHandle session, DisconnectReason reason) = 0;
        };

        // -----------------------------------------------------------------
        // VideoSenderCallback
        //
        // AMD: Implement when server sends video to clients.
        // Notifications for stream subscription, readiness, force update
        // (IDR request), init request, and receiver-requested quality changes.
        // -----------------------------------------------------------------

        class VideoSenderCallback
        {
        public:
            virtual void OnVideoStreamSubscribed(SessionHandle session, StreamID streamID) = 0;
            virtual void OnVideoStreamUnsubscribed(SessionHandle session, StreamID streamID) = 0;
            virtual void OnReadyToReceiveVideo(SessionHandle session, StreamID streamID, InitID initID) = 0;

            virtual void OnForceUpdateRequest(StreamID streamID) = 0;
            virtual void OnVideoRequestInit(SessionHandle session, StreamID streamID) = 0;

            virtual void OnBitrateChangeReceiverRequest(SessionHandle session, StreamID streamID, int64_t bitrate) = 0;
            virtual void OnFramerateChangeReceiverRequest(SessionHandle session, StreamID streamID, float framerate) = 0;
            virtual void OnResolutionChangeReceiverRequest(SessionHandle session, StreamID streamID, const NSize& resolution) = 0;

            // Player-selected frame rate. Returns false when switching is not
            // supported; otherwise `reply` is invoked exactly once, possibly
            // later and from another thread.
            virtual bool OnFramerateSwitchRequest(SessionHandle /*session*/, StreamID /*streamID*/,
                                                  uint32_t /*fps*/, uint32_t /*sequence*/,
                                                  FramerateSwitchReply /*reply*/)
            {
                return false;
            }

            // Current switching state for unsolicited pushes; false when unsupported.
            virtual bool GetFramerateSwitchState(StreamID /*streamID*/, FramerateSwitchState& /*state*/) const
            {
                return false;
            }

            // Player-selected resolution, same contract as OnFramerateSwitchRequest.
            virtual bool OnResolutionSwitchRequest(SessionHandle /*session*/, StreamID /*streamID*/,
                                                   uint8_t /*code*/, uint32_t /*sequence*/,
                                                   ResolutionSwitchReply /*reply*/)
            {
                return false;
            }

            virtual bool GetResolutionSwitchState(StreamID /*streamID*/, ResolutionSwitchState& /*state*/) const
            {
                return false;
            }

            // Player-selected size in pixels, same contract.
            virtual bool OnVideoModeRequest(SessionHandle /*session*/, StreamID /*streamID*/,
                                            uint32_t /*width*/, uint32_t /*height*/, uint32_t /*sequence*/,
                                            VideoModeReply /*reply*/)
            {
                return false;
            }

            virtual bool GetVideoModeState(StreamID /*streamID*/, VideoModeState& /*state*/) const
            {
                return false;
            }

            // Sizes this session may switch to.
            virtual std::vector<VideoModeInfo> GetVideoModes(StreamID /*streamID*/) const
            {
                return {};
            }

            // Called once per new session, before its offer. `limit` is what the
            // player's plan allows, `start` the picture to begin with; zeros mean
            // the server's own limits and the picture as it is.
            struct SessionPicture { uint32_t width = 0, height = 0, fps = 0; };
            virtual void OnSessionStart(StreamID /*streamID*/, const SessionPicture& /*limit*/,
                                        const SessionPicture& /*start*/)
            {
            }

            // Asked once per new session, before its offer: stream HDR10 (HEVC
            // Main10, BT.2020 PQ) or SDR in the launch codec. Returns whether HDR10
            // will be sent. The switch itself completes later, starting with an IDR.
            virtual bool OnDynamicRangeRequest(StreamID /*streamID*/, bool /*hdr10*/)
            {
                return false;
            }
        };

        // -----------------------------------------------------------------
        // VideoStatsCallback
        //
        // AMD: Implement when client sends video stats to server.
        // Stats struct contains latency breakdown, framerate, decoder queue depth.
        // -----------------------------------------------------------------

        class VideoStatsCallback
        {
        public:
            struct Stats
            {
                npts        lastStatsTime;
                float       receiverFramerate;
                float       avgSendTime;
                int64_t     decoderQueueDepth;
                int64_t     keyFrameReqCount;
                float       fullLatency;
                float       clientLatency;
                float       decoderLatency;
                float       serverLatency;
                float       encoderLatency;
                float       networkLatency;

                // NimbusStream additions for WebRTC stats
                float       jitterMs            = 0.0f;     // RTP jitter (ms)
                float       packetLossPercent   = 0.0f;     // Packet loss percentage
                int64_t     rttMs               = 0;        // Round-trip time (ms)
                int64_t     nackCount           = 0;        // NACK requests sent
                int64_t     pliCount            = 0;        // Picture Loss Indication count
                int64_t     firCount            = 0;        // Full Intra Request count
            };

        public:
            virtual void OnVideoStats(SessionHandle session, StreamID streamID, const Stats& stats) = 0;
            virtual void OnOriginPts(SessionHandle session, StreamID streamID, npts originPts) = 0;
        };

        // -----------------------------------------------------------------
        // VideoReceiverCallback
        //
        // AMD: Implement when server receives video from clients
        // (virtual webcam, AR feed, etc.)
        // -----------------------------------------------------------------

        class VideoReceiverCallback
        {
        public:
            virtual void OnVideoInit(SessionHandle session, StreamID streamID, const char* codec, InitID initID,
                    const NSize& streamResolution, const NRect& viewport, uint32_t bitDepth, bool stereoscopic, bool foveated,
                    const void* initBlock, size_t initBlockSize) = 0;
            virtual void OnVideoFrame(SessionHandle session, StreamID streamID, const ReceivableVideoFrame& frame) = 0;
        };

        // -----------------------------------------------------------------
        // AudioSenderCallback
        //
        // AMD: Implement when server sends audio to clients.
        // -----------------------------------------------------------------

        class AudioSenderCallback
        {
        public:
            virtual void OnAudioStreamSubscribed(SessionHandle session, StreamID streamID) = 0;
            virtual void OnAudioStreamUnsubscribed(SessionHandle session, StreamID streamID) = 0;
            virtual void OnReadyToReceiveAudio(SessionHandle session, StreamID streamID, InitID initID) = 0;

            virtual void OnAudioRequestInit(SessionHandle session, StreamID streamID) = 0;
        };

        // -----------------------------------------------------------------
        // AudioReceiverCallback
        //
        // AMD: Implement when server receives audio from clients
        // (virtual microphone).
        // -----------------------------------------------------------------

        class AudioReceiverCallback
        {
        public:
            virtual void OnAudioInit(SessionHandle session, StreamID streamID, const char* codec, InitID initID,
                    uint32_t channels, uint32_t layout, uint32_t samplingRate,
                    const void* initBlock, size_t initBlockSize) = 0;
            virtual void OnAudioBuffer(SessionHandle session, StreamID streamID, const ReceivableAudioBuffer& buffer) = 0;
        };

        // -----------------------------------------------------------------
        // InputControllerCallback
        //
        // AMD: Implement when server receives data from input devices
        // (kbd, mice, game controllers, trackable devices like HMDs).
        //
        // AMD uses ssdk::ctls::CtlEvent (AMFVariant-based) and
        // amf::AMF_VARIANT_TYPE for expected data type.
        // We use nsdk::NCtlEvent (std::variant-based) and remove the
        // GetExpectedEventDataType method since std::variant is self-describing.
        // -----------------------------------------------------------------

        class InputControllerCallback
        {
        public:
            virtual void OnControllerEnabled(SessionHandle session, const char* deviceID, ControllerType type) = 0;
            virtual void OnControllerDisabled(SessionHandle session, const char* deviceID) = 0;
            virtual void OnControllerInputEvent(SessionHandle session, const char* controlID, const NCtlEvent& event) = 0;
            virtual void OnTrackableDevicePoseChange(SessionHandle session, const char* deviceID, const Pose& pose) = 0;

            // Optional versioned gamepad attachment path. Existing native and
            // browser clients may still use OnControllerInputEvent; transports
            // call these only when both ends support the leased protocol.
            virtual nsdk::ctls::svr::ControllerAttachmentResponse AttachGamepad(
                SessionHandle,
                const nsdk::ctls::svr::ControllerAttachmentRequest&)
            {
                return {};
            }
            virtual bool DetachGamepad(
                SessionHandle,
                uint8_t,
                uint32_t,
                uint32_t,
                bool)
            {
                return false;
            }
            virtual nsdk::ctls::svr::ControllerAttachmentResponse KeepGamepadLeaseAlive(
                SessionHandle,
                uint8_t,
                uint32_t,
                uint32_t)
            {
                return {};
            }
            virtual bool DispatchGamepadInput(
                SessionHandle,
                uint8_t,
                uint32_t,
                uint32_t,
                bool,
                const char*,
                const nsdk::NCtlEvent&)
            {
                return false;
            }
            virtual bool DispatchGamepadAnalog(
                SessionHandle,
                uint8_t,
                uint32_t,
                uint32_t,
                const nsdk::ctls::svr::GamepadAnalogState&)
            {
                return false;
            }
            virtual void ReleaseGamepadLeases(SessionHandle) {}
        };

        // -----------------------------------------------------------------
        // ApplicationCallback
        //
        // AMD: Implement when the application defines custom messages.
        // -----------------------------------------------------------------

        class ApplicationCallback
        {
        public:
            virtual void OnAppMessage(SessionHandle session, const void* buf, size_t size) = 0;
        };

        // -----------------------------------------------------------------
        // ServerInitParameters
        //
        // AMD: Base class for transport-specific server parameters.
        // Holds callback pointers and video/audio stream descriptor lists.
        // Protected ctor prevents direct instantiation — concrete transports
        // derive from this to add transport-specific parameters.
        // -----------------------------------------------------------------

        class ServerInitParameters
        {
        public:
            typedef std::vector<VideoStreamDescriptor> VideoStreams;
            typedef std::vector<AudioStreamDescriptor> AudioStreams;

        protected:
            ServerInitParameters() = default;
            virtual ~ServerInitParameters() = default;

        public:
            inline void SetCallback(ConnectionManagerCallback* cb) noexcept { m_CMCallback = cb; }
            inline void SetCallback(VideoSenderCallback* cb) noexcept { m_VSCallback = cb; }
            inline void SetCallback(VideoStatsCallback* cb) noexcept { m_StatsCallback = cb; }
            inline void SetCallback(VideoReceiverCallback* cb) noexcept { m_VRCallback = cb; }
            inline void SetCallback(AudioSenderCallback* cb) noexcept { m_ASCallback = cb; }
            inline void SetCallback(AudioReceiverCallback* cb) noexcept { m_ARCallback = cb; }
            inline void SetCallback(InputControllerCallback* cb) noexcept { m_ICCallback = cb; }
            inline void SetCallback(ApplicationCallback* cb) noexcept { m_AppCallback = cb; }

            inline ConnectionManagerCallback* GetConnectionManagerCallback() const noexcept { return m_CMCallback; }
            inline VideoSenderCallback* GetVideoSenderCallback() const noexcept { return m_VSCallback; }
            inline VideoStatsCallback* GetVideoStatsCallback() const noexcept { return m_StatsCallback; }
            inline VideoReceiverCallback* GetVideoReceiverCallback() const noexcept { return m_VRCallback; }
            inline AudioSenderCallback* GetAudioSenderCallback() const noexcept { return m_ASCallback; }
            inline AudioReceiverCallback* GetAudioReceiverCallback() const noexcept { return m_ARCallback; }
            inline InputControllerCallback* GetInputControllerCallback() const noexcept { return m_ICCallback; }
            inline ApplicationCallback* GetAppCallback() const noexcept { return m_AppCallback; }

            inline const VideoStreams& GetVideoStreams() const noexcept { return m_VideoStreams; }
            inline void AddVideoStream(const VideoStreamDescriptor& streamDescriptor) noexcept { m_VideoStreams.push_back(streamDescriptor); }

            inline const AudioStreams& GetAudioStreams() const noexcept { return m_AudioStreams; }
            inline void AddAudioStream(const AudioStreamDescriptor& streamDescriptor) noexcept { m_AudioStreams.push_back(streamDescriptor); }

        protected:
            ConnectionManagerCallback*  m_CMCallback    = nullptr;
            VideoSenderCallback*        m_VSCallback    = nullptr;
            VideoStatsCallback*         m_StatsCallback = nullptr;
            VideoReceiverCallback*      m_VRCallback    = nullptr;
            AudioSenderCallback*        m_ASCallback    = nullptr;
            AudioReceiverCallback*      m_ARCallback    = nullptr;
            InputControllerCallback*    m_ICCallback    = nullptr;
            ApplicationCallback*        m_AppCallback   = nullptr;
            std::vector<VideoStreamDescriptor>  m_VideoStreams;
            std::vector<AudioStreamDescriptor>  m_AudioStreams;
        };

    public:
        // -----------------------------------------------------------------
        // Lifecycle
        // -----------------------------------------------------------------

        virtual Result Start(const ServerInitParameters& params) = 0;
        virtual Result Shutdown() = 0;

        // -----------------------------------------------------------------
        // Session management
        // -----------------------------------------------------------------

        virtual size_t GetActiveConnectionCount() const noexcept = 0;
        virtual bool   IsSessionActive(SessionHandle session) const noexcept = 0;
        virtual Result Disconnect(SessionHandle session) noexcept = 0;
        virtual Result DisconnectAllSessions() noexcept = 0;

        // -----------------------------------------------------------------
        // Video
        //
        // AMD: SendVideoInit sends codec init block (SPS+PPS for H.264,
        // VPS+SPS+PPS for HEVC, sequence header for AV1).
        // SendVideoFrame sends encoded frame with subframes.
        // -----------------------------------------------------------------

        virtual Result SendVideoInit(SessionHandle session, const char* codec, StreamID streamID, InitID initID,
                                     const NSize& streamResolution, const NRect& viewport, uint32_t bitDepth,
                                     bool stereoscopic, bool foveated, const void* initBlock, size_t initBlockSize) = 0;
        virtual Result SendVideoFrame(SessionHandle session, StreamID streamID, const TransmittableVideoFrame& frame) = 0;

        // -----------------------------------------------------------------
        // Audio
        //
        // AMD: SendAudioInit sends codec init block.
        // SendAudioBuffer sends encoded audio data.
        // We replace amf::AMF_AUDIO_FORMAT with NAudioFormat.
        // -----------------------------------------------------------------

        virtual Result SendAudioInit(SessionHandle session, const char* codec, StreamID streamID, InitID initID, uint32_t channels,
                                     uint32_t layout, NAudioFormat format, uint32_t samplingRate, const void* initBlock, size_t initBlockSize) = 0;
        virtual Result SendAudioBuffer(SessionHandle session, StreamID streamID, const TransmittableAudioBuffer& buf) = 0;

        // -----------------------------------------------------------------
        // Controllers
        //
        // AMD: SendControllerEvent sends input events to clients.
        // We replace ssdk::ctls::CtlEvent with NCtlEvent.
        // -----------------------------------------------------------------

        virtual Result SendControllerEvent(const char* controlID, const NCtlEvent* pEvent) = 0;

        // Vibration for the one session that owns the controller.
        virtual void SendGamepadRumble(const nsdk::ctls::svr::GamepadRumbleMessage& /*message*/) {}

        // -----------------------------------------------------------------
        // Cursor
        //
        // AMD: Cursor-related messages reflect the state of the server
        // and are broadcast to all active sessions.
        // -----------------------------------------------------------------

        virtual Result SetCursor(const Cursor& cursor) = 0;
        virtual Result MoveCursor(float x, float y) = 0;
        virtual Result HideCursor() = 0;

        // -----------------------------------------------------------------
        // Application-specific communications
        // -----------------------------------------------------------------

        virtual Result SendApplicationMessage(SessionHandle session, const void* msg, size_t size) = 0;

        // -----------------------------------------------------------------
        // Security
        //
        // AMD: SetSessionSecurity sets per-session AES encryption passphrase.
        // For WebRTC, DTLS-SRTP handles encryption automatically, but this
        // can be used for additional application-layer encryption.
        // -----------------------------------------------------------------

        virtual Result SetSessionSecurity(SessionHandle session, const char* cipherPassphrase) = 0;

        // -----------------------------------------------------------------
        // Video Stream Resize (NVIDIA Omniverse StreamSDK pattern)
        //
        // Omniverse docs: "The server supports two types of resizing:
        //   Static Resizing: Before client connection (via resizeVideoStreamStatic)
        //   Dynamic Resizing: After client connection (via resizeVideoStreamDynamic)"
        //
        // Static resize changes the capture/encode resolution before any
        // client connects. Dynamic resize changes resolution mid-stream
        // using NvEncReconfigureEncoder (requires maxEncodeWidth/Height
        // set at NVENC init time).
        //
        // AMD equivalent: OnResolutionChangeReceiverRequest callback fires
        // when the client requests a resolution change. The server then
        // reconfigures the encoder and sends a new VideoInit.
        // -----------------------------------------------------------------

        virtual Result ResizeVideoStreamStatic(StreamID streamID, int32_t width, int32_t height)
        {
            // Default no-op — transports that support resize override this.
            (void)streamID; (void)width; (void)height;
            return Result::NOT_SUPPORTED;
        }

        virtual Result ResizeVideoStreamDynamic(SessionHandle session, StreamID streamID, int32_t width, int32_t height)
        {
            // Default no-op — transports that support dynamic resize override this.
            (void)session; (void)streamID; (void)width; (void)height;
            return Result::NOT_SUPPORTED;
        }

        // -----------------------------------------------------------------
        // CUDA Buffer Streaming (NVIDIA Omniverse StreamSDK pattern)
        //
        // Omniverse docs:
        //   server->streamVideoCudaBuffer(cudaBuffer, pitchBytes, width, height)
        //   "CUDA Integration: Direct streaming from CUDA buffers for
        //    high-performance encoding"
        //
        // This accepts a raw CUDA device pointer containing an NV12/ARGB
        // frame and handles encoding + transport internally. This is the
        // Omniverse pattern where the SDK owns the encoder.
        //
        // Our primary path uses NvencPassThroughEncoder (Jetson pattern)
        // where the application owns the encoder. StreamVideoCudaBuffer
        // provides the Omniverse-compatible path where the SDK owns the
        // encoder and the application just provides raw frames.
        //
        // Parameters:
        //   cudaBuffer  — CUdeviceptr to NV12 or ARGB frame in GPU memory
        //   pitchBytes  — row pitch in bytes (for 2D allocations)
        //   width       — frame width in pixels
        //   height      — frame height in pixels
        //   format      — pixel format (NV12, ARGB, etc.)
        //   session     — target session (0 = broadcast to all)
        //   streamID    — target stream
        // -----------------------------------------------------------------

        enum class CudaBufferFormat : uint32_t
        {
            NV12    = 0,    // Semi-planar YUV 4:2:0 (NVENC native input)
            ARGB    = 1,    // 32-bit ARGB (requires CUDA colorspace conversion)
            ABGR    = 2,    // 32-bit ABGR
            P010    = 3,    // 10-bit semi-planar YUV 4:2:0 (HDR)
        };

        virtual Result StreamVideoCudaBuffer(
            void* cudaBuffer, size_t pitchBytes,
            int32_t width, int32_t height,
            CudaBufferFormat format = CudaBufferFormat::NV12,
            SessionHandle session = 0,
            StreamID streamID = DEFAULT_STREAM)
        {
            // Default no-op — transports with CUDA integration override this.
            (void)cudaBuffer; (void)pitchBytes; (void)width; (void)height;
            (void)format; (void)session; (void)streamID;
            return Result::NOT_SUPPORTED;
        }
    };

} // namespace nsdk::transport_common

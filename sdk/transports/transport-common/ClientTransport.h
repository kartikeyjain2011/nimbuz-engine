/*
 * NimbusStream SDK — Client Transport Interface
 *
 * File #003
 * AMD reference: sdk/transports/transport-common/ClientTransport.h
 * Namespace: nsdk::transport_common (AMD: ssdk::transport_common)
 *
 * AMD's ClientTransport.h defines:
 *   - ClientTransport class inheriting Transport
 *   - ServerDescriptor nested class (name, url, description, video/audio streams)
 *   - 7 nested callback interfaces:
 *     ConnectionManagerCallback (established/terminated with TerminationReason)
 *     VideoSenderCallback (subscribe/unsubscribe/ready/bitrate/fps/res/keyframe/QoS/stats)
 *     VideoReceiverCallback (OnVideoInit, OnVideoFrame, OnVideoServerStats)
 *     AudioSenderCallback (subscribe/unsubscribe/ready)
 *     AudioReceiverCallback (OnAudioInit, OnAudioBuffer)
 *     InputControllerCallback (enable/disable/event)
 *     CursorCallback (OnCursorChanged, OnCursorHidden)
 *     ApplicationCallback (OnAppMessage)
 *   - ClientInitParameters (callback pointers)
 *   - StatsSnapshot (virtual base for transport-specific stats)
 *   - Pure virtual methods: Start, Shutdown, FindServers, Connect, Disconnect,
 *     Subscribe/Unsubscribe, SendVideoInit/Frame, SendAudioInit/Buffer,
 *     SendControllerEvent, SendTrackableDevicePose, SendDeviceConnected/Disconnected,
 *     SendStats, SendApplicationMessage
 *
 * NimbusStream changes:
 *   - ssdk::ctls::CtlEvent → nsdk::NCtlEvent (std::variant-based)
 *   - ssdk::ctls::CTRL_DEVICE_TYPE → nsdk::NCtlDeviceType
 *   - amf::AMFVariant → nsdk::NVariant (std::variant)
 *   - amf::AMFPropertyStorage → not needed (stats via StatsSnapshot)
 *   - amf::AMF_AUDIO_FORMAT → nsdk::NAudioFormat
 *   - AMFSize → NSize, AMFRect → NRect
 *   - amf_pts → npts
 *   - Same class hierarchy, same callback structure, same pure virtual methods
 *   - Added: WebRTC-specific termination reasons
 *   - Added: WebRTC QoS callbacks (REMB, TWCC)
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

#include <string>
#include <memory>
#include <vector>

namespace nsdk::transport_common
{
    // =========================================================================
    // ClientTransport — pure virtual client-side transport interface
    //
    // AMD: ssdk::transport_common::ClientTransport
    //   - Inherits Transport
    //   - All concrete client transports (WebRTC, WebSocket, QUIC) implement this
    //   - ServerDescriptor for discovered servers
    //   - 7 callback interfaces for application notifications
    //   - ClientInitParameters for configuration
    //   - StatsSnapshot for transport-specific statistics
    // =========================================================================

    class ClientTransport : public Transport
    {
    public:
        typedef std::shared_ptr<ClientTransport>    Ptr;

        // -----------------------------------------------------------------
        // ServerDescriptor
        //
        // AMD: Nested class describing a discovered server.
        // Contains server name, URL, description, and available video/audio
        // stream descriptors. Protected ctor — concrete transports derive.
        // -----------------------------------------------------------------

        class ServerDescriptor
        {
        public:
            typedef std::shared_ptr<ServerDescriptor>   Ptr;

        protected:
            ServerDescriptor() = default;
            ServerDescriptor(const std::string& name, const std::string& url, const std::string& description);
        public:
            virtual ~ServerDescriptor() = default;

            inline const std::string& GetUrl() const noexcept { return m_Url; }
            inline const std::string& GetName() const noexcept { return m_Name; }
            inline const std::string& GetDescription() const noexcept { return m_Description; }

            inline const std::vector<VideoStreamDescriptor>& GetVideoStreams() const noexcept { return m_VideoStreams; }
            inline std::vector<VideoStreamDescriptor>& GetVideoStreams() noexcept { return m_VideoStreams; }
            inline void AddVideoStream(const VideoStreamDescriptor& streamDescriptor) noexcept { m_VideoStreams.push_back(streamDescriptor); }

            inline const std::vector<AudioStreamDescriptor>& GetAudioStreams() const noexcept { return m_AudioStreams; }
            inline std::vector<AudioStreamDescriptor>& GetAudioStreams() noexcept { return m_AudioStreams; }
            inline void AddAudioStream(const AudioStreamDescriptor& streamDescriptor) noexcept { m_AudioStreams.push_back(streamDescriptor); }

        protected:
            std::string     m_Url;
            std::string     m_Name;
            std::string     m_Description;
            std::vector<VideoStreamDescriptor>  m_VideoStreams;
            std::vector<AudioStreamDescriptor>  m_AudioStreams;
        };

        // -----------------------------------------------------------------
        // ConnectionManagerCallback
        //
        // AMD: Notifications for connection establishment and termination.
        // TerminationReason: CLOSED_BY_SERVER, CLOSED_BY_CLIENT, TIMEOUT.
        // -----------------------------------------------------------------

        class ConnectionManagerCallback
        {
        public:
            enum class TerminationReason
            {
                CLOSED_BY_SERVER,           //  Connection was closed by the server
                CLOSED_BY_CLIENT,           //  Connection was closed by client
                TIMEOUT,                    //  Connection timed out
                ICE_FAILURE,                //  NimbusStream: WebRTC ICE connectivity check failed
                DTLS_FAILURE,               //  NimbusStream: DTLS handshake failed
                SIGNALING_ERROR             //  NimbusStream: WebSocket signaling channel error
            };

        public:
            virtual void OnConnectionEstablished(const ServerDescriptor& server) = 0;
            virtual void OnConnectionTerminated(TerminationReason reason) = 0;
        };

        // -----------------------------------------------------------------
        // VideoSenderCallback
        //
        // AMD: Implement when client sends video to server (reverse streaming).
        // Includes subscription, readiness, quality change requests from
        // both receiver and QoS, key frame requests, and stats.
        //
        // AMD uses amf::AMFPropertyStorage* for stats — we use void* as a
        // placeholder that concrete transports cast to their stats type.
        // -----------------------------------------------------------------

        class VideoSenderCallback
        {
        public:
            virtual void OnVideoStreamSubscribed(StreamID streamID) = 0;
            virtual void OnVideoStreamUnsubscribed(StreamID streamID) = 0;
            virtual void OnReadyToReceiveVideo(StreamID streamID, int64_t initID) = 0;

            virtual void OnBitrateChangeReceiverRequest(StreamID streamID, int64_t bitrate) = 0;
            virtual void OnFramerateChangeReceiverRequest(StreamID streamID, float framerate) = 0;
            virtual void OnResolutionChangeReceiverRequest(StreamID streamID, const NSize& resolution) = 0;

            virtual void OnKeyFrameRequest(StreamID streamID) = 0;

            virtual void OnBitrateChangeByQoS(int64_t bitrate, StreamID streamID) = 0;
            virtual void OnFramerateChangeByQoS(float framerate, StreamID streamID) = 0;
            virtual void OnResolutionChangeByQoS(const NSize& resolution, StreamID streamID) = 0;

            virtual void OnVideoStats(StreamID streamID, void* stats) = 0;
        };

        // -----------------------------------------------------------------
        // VideoReceiverCallback
        //
        // AMD: Implement when client receives video from server.
        // OnVideoInit returns bool (true = accept, false = reject).
        // -----------------------------------------------------------------

        class VideoReceiverCallback
        {
        public:
            virtual bool OnVideoInit(const char* codec, StreamID streamID, int64_t initID,
                const NSize& streamResolution, const NRect& viewport, uint32_t bitDepth,
                bool stereoscopic, bool foveated, const void* initBlock, size_t initBlockSize) = 0;
            virtual void OnVideoFrame(StreamID streamID, const ReceivableVideoFrame& frame) = 0;
            virtual void OnVideoServerStats(StreamID streamID, void* stats) = 0;
        };

        // -----------------------------------------------------------------
        // AudioSenderCallback
        //
        // AMD: Implement when client sends audio to server (microphone).
        // -----------------------------------------------------------------

        class AudioSenderCallback
        {
        public:
            virtual void OnAudioStreamSubscribed(StreamID streamID) = 0;
            virtual void OnAudioStreamUnsubscribed(StreamID streamID) = 0;
            virtual void OnReadyToReceiveAudio(StreamID streamID, int64_t initID) = 0;
        };

        // -----------------------------------------------------------------
        // AudioReceiverCallback
        //
        // AMD: Implement when client receives audio from server.
        // OnAudioInit returns bool (true = accept, false = reject).
        // We replace amf::AMF_AUDIO_FORMAT with NAudioFormat.
        // -----------------------------------------------------------------

        class AudioReceiverCallback
        {
        public:
            virtual bool OnAudioInit(const char* codec, StreamID streamID, int64_t initID,
                uint32_t channels, uint32_t layout, uint32_t samplingRate, NAudioFormat format,
                const void* initBlock, size_t initBlockSize) = 0;
            virtual void OnAudioBuffer(StreamID streamID, const ReceivableAudioBuffer& buffer) = 0;
            virtual void OnAudioInitRequest(StreamID streamID) {}
            virtual void OnAudioInitAck(StreamID streamID, InitID initID, bool ack) {}
        };

        // -----------------------------------------------------------------
        // InputControllerCallback
        //
        // AMD: Implement when client receives input events from server.
        // AMD uses amf::AMFVariant for event values.
        // We use nsdk::NVariant (std::variant).
        // -----------------------------------------------------------------

        class InputControllerCallback
        {
        public:
            virtual void OnControllerEnabled(const char* deviceID, ControllerType type) = 0;
            virtual void OnControllerDisabled(const char* deviceID) = 0;
            virtual void OnControllerInputEvent(const char* controlID, const NVariant& event) = 0;
        };

        // -----------------------------------------------------------------
        // CursorCallback
        //
        // AMD: Notifications for cursor shape changes and hide events.
        // -----------------------------------------------------------------

        class CursorCallback
        {
        public:
            virtual void OnCursorChanged(const Cursor& cursor) = 0;
            virtual void OnCursorHidden() = 0;
        };

        // -----------------------------------------------------------------
        // ApplicationCallback
        //
        // AMD: Implement when the application defines custom messages.
        // -----------------------------------------------------------------

        class ApplicationCallback
        {
        public:
            virtual void OnAppMessage(const void* buf, size_t size) = 0;
        };

        // -----------------------------------------------------------------
        // ClientInitParameters
        //
        // AMD: Base class for transport-specific client parameters.
        // Holds callback pointers. Protected ctor — concrete transports
        // derive from this to add transport-specific parameters.
        // -----------------------------------------------------------------

        class ClientInitParameters
        {
        protected:
            ClientInitParameters() = default;
        public:
            virtual ~ClientInitParameters() = default;

            inline ConnectionManagerCallback* GetConnectionManagerCallback() const noexcept { return m_CMCallback; }
            inline VideoSenderCallback* GetVideoSenderCallback() const noexcept { return m_VSCallback; }
            inline VideoReceiverCallback* GetVideoReceiverCallback() const noexcept { return m_VRCallback; }
            inline AudioSenderCallback* GetAudioSenderCallback() const noexcept { return m_ASCallback; }
            inline AudioReceiverCallback* GetAudioReceiverCallback() const noexcept { return m_ARCallback; }
            inline InputControllerCallback* GetInputControllerCallback() const noexcept { return m_ICCallback; }
            inline ApplicationCallback* GetAppCallback() const noexcept { return m_AppCallback; }
            inline CursorCallback* GetCursorCallback() const noexcept { return m_CursorCallback; }

        protected:
            ConnectionManagerCallback*  m_CMCallback        = nullptr;
            VideoSenderCallback*        m_VSCallback        = nullptr;
            VideoReceiverCallback*      m_VRCallback        = nullptr;
            AudioSenderCallback*        m_ASCallback        = nullptr;
            AudioReceiverCallback*      m_ARCallback        = nullptr;
            InputControllerCallback*    m_ICCallback        = nullptr;
            ApplicationCallback*        m_AppCallback       = nullptr;
            CursorCallback*             m_CursorCallback    = nullptr;
        };

        // -----------------------------------------------------------------
        // StatsSnapshot
        //
        // AMD: Virtual base for transport-specific statistics snapshots.
        // Concrete transports derive from this to add their own stats fields.
        // -----------------------------------------------------------------

        class StatsSnapshot
        {
        public:
            virtual ~StatsSnapshot() = default;
            virtual npts GetFullLatency() const { return 0; }
            virtual npts GetClientLatency() const { return 0; }
            virtual npts GetServerLatency() const { return 0; }
            virtual npts GetEncoderLatency() const { return 0; }
            virtual npts GetNetworkLatency() const { return 0; }
            virtual npts GetDecoderLatency() const { return 0; }
            virtual npts GetDecryptLatency() const { return 0; }
            virtual uint32_t GetDecoderQueueDepth() const { return 0; }
            virtual npts GetAVDesync() const { return 0; }
            virtual float GetFramerate() const { return 0.0f; }
        };

    public:
        // -----------------------------------------------------------------
        // Lifecycle
        // -----------------------------------------------------------------

        virtual Result Start(const ClientInitParameters& params) = 0;
        virtual Result Shutdown() = 0;

        // -----------------------------------------------------------------
        // Discovery & Connection
        // -----------------------------------------------------------------

        virtual Result FindServers() = 0;

        virtual Result Connect(const char* url) = 0;
        virtual Result Disconnect() = 0;

        // -----------------------------------------------------------------
        // Stream subscription
        // -----------------------------------------------------------------

        virtual Result SubscribeToVideoStream(StreamID streamID = DEFAULT_STREAM) = 0;
        virtual Result SubscribeToAudioStream(StreamID streamID = DEFAULT_STREAM) = 0;
        virtual Result UnsubscribeFromVideoStream(StreamID streamID = DEFAULT_STREAM) = 0;
        virtual Result UnsubscribeFromAudioStream(StreamID streamID = DEFAULT_STREAM) = 0;

        // -----------------------------------------------------------------
        // Video (reverse streaming: client → server)
        // -----------------------------------------------------------------

        virtual Result SendVideoInit(const char* codec, StreamID streamID, InitID initID,
                                     const NSize& streamResolution, const NRect& viewport, uint32_t bitDepth,
                                     const void* initBlock, size_t initBlockSize) = 0;
        virtual Result SendVideoFrame(StreamID streamID, const TransmittableVideoFrame& frame) = 0;

        // -----------------------------------------------------------------
        // Audio (reverse streaming: client → server, e.g. microphone)
        // -----------------------------------------------------------------

        virtual Result SendAudioInit(const char* codec, StreamID streamID, InitID initID,
                                     NAudioFormat format, uint32_t channels, uint32_t layout, uint32_t samplingRate,
                                     const void* initBlock, size_t initBlockSize) = 0;
        virtual Result SendAudioBuffer(StreamID streamID, const TransmittableAudioBuffer& buf) = 0;

        // -----------------------------------------------------------------
        // Controllers
        //
        // AMD: SendControllerEvent sends input events to server.
        // SendTrackableDevicePose sends VR headset/controller pose.
        // We replace ssdk::ctls::CtlEvent with NCtlEvent.
        // -----------------------------------------------------------------

        virtual Result SendControllerEvent(const char* controlID, const NCtlEvent& event) = 0;
        virtual Result SendTrackableDevicePose(const char* deviceID, const Pose& pose) = 0;

        // -----------------------------------------------------------------
        // Device management
        //
        // AMD: Notify server when input devices connect/disconnect.
        // We replace ssdk::ctls::CTRL_DEVICE_TYPE with NCtlDeviceType.
        // -----------------------------------------------------------------

        virtual Result SendDeviceConnected(const char* deviceID, NCtlDeviceType eType, const char* description) = 0;
        virtual Result SendDeviceDisconnected(const char* deviceID) = 0;

        // -----------------------------------------------------------------
        // Statistics
        // -----------------------------------------------------------------

        virtual Result SendStats(StreamID streamID, const StatsSnapshot& statsSnapshot) = 0;

        // -----------------------------------------------------------------
        // Application-specific communications
        // -----------------------------------------------------------------

        virtual Result SendApplicationMessage(const void* msg, size_t size) = 0;
    };

} // namespace nsdk::transport_common

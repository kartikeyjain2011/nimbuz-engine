/*
 * NimbusStream SDK — Client Transport Implementation
 *
 * File #8 of 38 — Section 2: transport-nimbus
 * AMD reference: sdk/transports/transport-amd/ClientTransportImpl.h
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * AMD's ClientTransportImpl.h defines:
 *   - ClientInitParametersAMD: client-specific init params
 *   - ServerDescriptorAMD: server descriptor for discovered servers
 *   - ClientTransportImpl: concrete client transport implementing ClientTransport +
 *     ReceiverCallback, with message routing for all channel types
 *
 * NimbusStream changes:
 *   - void* → removed, std::recursive_mutex → std::recursive_mutex
 *   - std::thread → std::thread, npts → npts
 *   - NSize → NSize, NRect → NRect, NAudioFormat → NAudioFormat
 *   - NCtlEvent → nsdk::NCtlEvent
 *   - Same message routing, same subscription management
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

#include "../transport-common/ClientTransport.h"
#include "TransportClient.h"
#include "TransportSession.h"
#include "util/encryption/NCipher.h"

#include <set>
#include <map>
#include <mutex>
#include <thread>
#include <atomic>
#include <memory>

namespace nsdk::transport_nimbus
{
    using namespace nsdk::transport_common;

    // Forward declarations
    class ClientImpl;
    class ClientSessionImpl;
    class Message;

    static const uint8_t TURNAROUND_LATENCY_MESSAGE_PERIOD = 16; // ms

    class ClientTransportImpl : public ClientTransport, public ReceiverCallback
    {
    public:
        typedef std::shared_ptr<ClientTransportImpl> Ptr;

        class ClientInitParametersNimbus : public ClientInitParameters
        {
        public:
            ClientInitParametersNimbus() = default;

            // Callback setters (AMD: ClientInitParametersAMD has these)
            inline void SetConnectionManagerCallback(ConnectionManagerCallback* cb) noexcept { m_CMCallback = cb; }
            inline void SetVideoSenderCallback(VideoSenderCallback* cb) noexcept { m_VSCallback = cb; }
            inline void SetVideoReceiverCallback(VideoReceiverCallback* cb) noexcept { m_VRCallback = cb; }
            inline void SetAudioSenderCallback(AudioSenderCallback* cb) noexcept { m_ASCallback = cb; }
            inline void SetAudioReceiverCallback(AudioReceiverCallback* cb) noexcept { m_ARCallback = cb; }
            inline void SetInputControllerCallback(InputControllerCallback* cb) noexcept { m_ICCallback = cb; }
            inline void SetAppCallback(ApplicationCallback* cb) noexcept { m_AppCallback = cb; }
            inline void SetCursorCallback(CursorCallback* cb) noexcept { m_CursorCallback = cb; }
            inline void SetServerEnumCallback(ServerEnumCallback* cb) noexcept { m_ServerEnumCallback = cb; }

            inline const std::string GetID() const noexcept { return m_ID; }
            inline void SetID(const std::string& id) noexcept { m_ID = id; }

            inline const std::string GetDisplayModel() const noexcept { return m_displayModel; }
            inline void SetDisplayModel(const std::string& model) noexcept { m_displayModel = model; }

            inline int32_t GetDisplayWidth() const noexcept { return m_displayWidth; }
            inline void SetDisplayWidth(int32_t width) noexcept { m_displayWidth = width; }

            inline int32_t GetDisplayHeight() const noexcept { return m_displayHeight; }
            inline void SetDisplayHeight(int32_t height) noexcept { m_displayHeight = height; }

            inline float GetFramerate() const noexcept { return m_framerate; }
            inline void SetFramerate(float framerate) noexcept { m_framerate = framerate; }

            inline uint32_t GetBitrate() const noexcept { return m_bitrate; }
            inline void SetBitrate(uint32_t bitrate) noexcept { m_bitrate = bitrate; }

            inline int32_t GetDisplayClientWidth() const noexcept { return m_displayClientWidth; }
            inline void SetDisplayClientWidth(int32_t width) noexcept { m_displayClientWidth = width; }

            inline int32_t GetDisplayClientHeight() const noexcept { return m_displayClientHeight; }
            inline void SetDisplayClientHeight(int32_t height) noexcept { m_displayClientHeight = height; }

            inline uint16_t GetDiscoveryPort() const noexcept { return m_discoveryPort; }
            inline void SetDiscoveryPort(uint16_t port) noexcept { m_discoveryPort = port; }

            inline int64_t GetDatagramSize() { return m_DatagramSize; }
            inline void SetDatagramSize(int64_t datagramSize) { m_DatagramSize = datagramSize; }

            inline uint32_t GetLatencyMessagePeriod() const noexcept { return m_LatencyMessagePeriod; }
            inline void SetLatencyMessagePeriod(uint32_t period) noexcept { m_LatencyMessagePeriod = period; }

            inline const std::string GetPassphrase() const noexcept { return m_cipherPassphrase; }
            inline void SetPassphrase(const std::string& passphrase) noexcept { m_cipherPassphrase = passphrase; }

            inline ServerEnumCallback* GetServerEnumCallback() const noexcept { return m_ServerEnumCallback; }

        protected:
            std::string m_ID;
            std::string m_displayModel;
            int32_t     m_displayWidth = 0;
            int32_t     m_displayHeight = 0;
            float       m_framerate = 0.0f;
            uint32_t    m_bitrate = 0;
            int32_t     m_displayClientWidth = 0;
            int32_t     m_displayClientHeight = 0;
            uint16_t    m_discoveryPort = 0;
            uint32_t    m_LatencyMessagePeriod = TURNAROUND_LATENCY_MESSAGE_PERIOD;
            std::string m_cipherPassphrase;
            int64_t     m_DatagramSize{ 65507 };
            ServerEnumCallback* m_ServerEnumCallback = nullptr;
        };

        class ServerDescriptorNimbus : public ServerDescriptor
        {
        public:
            typedef std::shared_ptr<ServerDescriptor> Ptr;
            ServerDescriptorNimbus(const std::string& name, const std::string& url, const std::string& description)
                : ServerDescriptor(name, url, description) {}
        protected:
            ServerDescriptorNimbus() = default;
        };

        typedef std::unique_ptr<char[]> SendData;

    public:
        ClientTransportImpl() = default;
        virtual ~ClientTransportImpl();

        virtual Result Start(const ClientInitParameters& params) override;
        virtual Result Shutdown() override;
        virtual Result FindServers() override;
        virtual Result Connect(const char* url) override;
        virtual Result Disconnect() override;

        virtual Result SubscribeToVideoStream(StreamID streamID = DEFAULT_STREAM) override;
        virtual Result SubscribeToAudioStream(StreamID streamID = DEFAULT_STREAM) override;
        virtual Result UnsubscribeFromVideoStream(StreamID streamID = DEFAULT_STREAM) override;
        virtual Result UnsubscribeFromAudioStream(StreamID streamID = DEFAULT_STREAM) override;

        virtual Result SendVideoInit(const char* codec, StreamID streamID, InitID initID,
                                     const NSize& streamResolution, const NRect& viewport, uint32_t bitDepth,
                                     const void* initBlock, size_t initBlockSize) override;
        virtual Result SendVideoFrame(StreamID streamID, const TransmittableVideoFrame& frame) override;

        virtual Result SendAudioInit(const char* codec, StreamID streamID, InitID initID,
                                     NAudioFormat format, uint32_t channels, uint32_t layout, uint32_t samplingRate,
                                     const void* initBlock, size_t initBlockSize) override;
        virtual Result SendAudioBuffer(StreamID streamID, const TransmittableAudioBuffer& transmittableBuf) override;

        virtual Result SendControllerEvent(const char* controlID, const NCtlEvent& event) override;
        virtual Result SendTrackableDevicePose(const char* deviceID, const Pose& pose) override;
        virtual Result SendDeviceConnected(const char* deviceID, NCtlDeviceType eType, const char* description) override;
        virtual Result SendDeviceDisconnected(const char* deviceID) override;

        virtual Result SendStats(StreamID streamID, const StatsSnapshot& statsSnapshot) override;
        virtual Result SendApplicationMessage(const void* msg, size_t size) override;

        // ReceiverCallback
        virtual void OnMessageReceived(Session* session, Channel channel, int msgID,
                                       const void* msg, size_t messageSize) override;
        virtual void OnTerminate(Session* session, TerminationReason reason) override;

    protected:
        Result SendMessageWithData(Channel channel, Message* message, const void* data, size_t dataSize);
        void ProcessMessage(Session* session, Channel channel, int msgID, const void* msg, size_t messageSize);
        void OnServiceMessage(Session* session, const void* msg, size_t messageSize);
        void OnServiceConnectionRefused();
        void OnVideoOutMessage(Session* session, const void* msg, size_t messageSize);
        void OnVideoOutInit(Session* session, const void* msg, size_t messageSize);
        void OnVideoOutData(Session* session, const void* msg, size_t messageSize);
        void OnVideoOutCursor(Session* session, const void* msg, size_t messageSize);
        void OnAudioOutMessage(Session* session, const void* msg, size_t messageSize);
        void OnAudioOutInit(Session* session, const void* msg, size_t messageSize);
        void OnAudioOutData(Session* session, const void* msg, size_t messageSize);
        void OnAudioInMessage(Session* session, const void* msg, size_t messageSize);
        void OnSensorsInMessage(Session* session, const void* msg, size_t messageSize);
        void OnMiscOutMessage(Session* session, const void* msg, size_t messageSize);
        void OnSensorsOutMessage(Session* session, const void* msg, size_t messageSize);
        void OnUserDefinedMessage(Session* session, const void* msg, size_t messageSize);

        void OnServiceServerStat(Session* session, const void* msg, size_t messageSize);
        void TurnaroundLatencyThreadFunc();

        transport_common::Result SendMsg(Channel channel, const void* msg, size_t msgLen);
        Result SendVideoForceUpdate(StreamID streamID, uint64_t frameNumber, bool IDRframe);

    private:
        ClientInitParametersNimbus      m_clientInitParameters;
        std::shared_ptr<ClientImpl>     m_pClient;
        std::shared_ptr<NCipher>        m_pCipher;
        mutable std::recursive_mutex              m_CCCGuard;

        typedef std::set<StreamID> StreamIDSet;
        StreamIDSet                     m_SubscribedVideoStreams;
        StreamIDSet                     m_SubscribedAudioStreams;

        // AMD: ClientSessionImpl::Ptr m_pSession (COM-style ref-counted pointer)
        // We use raw pointer — session lifetime owned by ClientImpl::m_SessionOwner.
        // Must be Session* (not ClientSessionImpl*) because ConnectToServerAndQueryParameters
        // writes a Session* via the out-param, and multiple inheritance means
        // Session* and ClientSessionImpl* may have different pointer values.
        Session* m_pSession = nullptr;
        // AMD uses AMFCriticalSection which is recursive (Windows CRITICAL_SECTION).
        // We must use std::recursive_mutex because Connect() holds this lock and
        // calls OnConnectionEstablished callback which calls SendDeviceConnected →
        // SendMsg → locks m_SessionGuard again on the same thread.
        mutable std::recursive_mutex        m_SessionGuard;
        std::thread                     m_TurnaroundLatencyThread;
        std::atomic<bool>               m_LatencyThreadRunning{ false };

        // Turnaround latency measurement state
        std::recursive_mutex                      m_LatencyGuard;
        npts                            m_LatencyLastPts{ 0 };
        uint32_t                        m_LatencyPeriodMs{ TURNAROUND_LATENCY_MESSAGE_PERIOD };
        transport_common::StreamID      m_LatencyStreamID{ transport_common::DEFAULT_STREAM };

        class FrameLossInfo
        {
        public:
            uint64_t    m_lastFrameNumbers = 0;
            npts        m_LastIDRRequestTime = 0;
            bool        m_IDRRequestSent = false;
        };
        typedef std::map<StreamID, FrameLossInfo> FrameLossInfoMap;
        FrameLossInfoMap m_FrameLossInfoMap;
    };

} // namespace nsdk::transport_nimbus

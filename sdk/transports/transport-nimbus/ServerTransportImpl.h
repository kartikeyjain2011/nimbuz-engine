/*
 * NimbusStream SDK — Server Transport Implementation
 *
 * File #7 of 38 — Section 2: transport-nimbus
 * AMD reference: sdk/transports/transport-amd/ServerTransportImpl.h
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * AMD's ServerTransportImpl.h defines:
 *   - ServerInitParametersAmd: transport-specific server params
 *   - ServerTransportImpl: concrete server transport implementing ServerTransport +
 *     ReceiverCallback + OnFillOptionsCallback + OnClientConnectCallback
 *   - Manages subscribers, sessions, encryption ciphers
 *   - ExpiredSessionMonitor thread for cleanup
 *
 * NimbusStream changes:
 *   - void* → removed, std::recursive_mutex → std::recursive_mutex
 *   - npts → npts, NSize → NSize
 *   - NCtlEvent → nsdk::NCtlEvent
 *   - NCipher → NCipher
 *   - std::thread → std::thread
 *   - Same subscriber management, same message routing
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

#include "../transport-common/ServerTransport.h"
#include "TransportServerImpl.h"
#include "TransportSession.h"
#include "Subscriber.h"
#include "util/encryption/NCipher.h"

#include <unordered_map>
#include <map>
#include <vector>
#include <mutex>
#include <thread>
#include <atomic>
#include <memory>

namespace nsdk::transport_nimbus
{
    using namespace nsdk::transport_common;

    // Type alias for byte arrays (replaces AMD's AMFByteArray)
    using NByteArray = std::vector<uint8_t>;

    // Forward declarations
    class ServerImpl;
    class HelloResponse;

    class ServerTransportImpl :
        public ServerTransport,
        public ReceiverCallback,
        public OnFillOptionsCallback,
        public OnClientConnectCallback
    {
    public:
        class ServerInitParametersNimbus : public ServerTransport::ServerInitParameters
        {
        public:
            ServerInitParametersNimbus();
            virtual ~ServerInitParametersNimbus() = default;

            inline bool GetNetwork() const { return m_bNetwork; }
            void SetNetwork(bool bNetwork) { m_bNetwork = bNetwork; }

            inline ServerTransport::NETWORK_TYPE GetNetworkType() const { return m_NetworkType; }
            void SetNetworkType(ServerTransport::NETWORK_TYPE networkType) { m_NetworkType = networkType; }

            inline int64_t GetPort() const { return m_Port; }
            void SetPort(int64_t port) { m_Port = port; }

            inline int64_t GetDatagramSize() const { return m_DatagramSize; }
            void SetDatagramSize(int64_t datagramSize) { m_DatagramSize = datagramSize; }

            inline const std::string& GetBindInterface() const { return m_BindInterface; }
            void SetBindInterface(const std::string& bindInterface) { m_BindInterface = bindInterface; }

            inline const std::string& GetHostName() const { return m_HostName; }
            void SetHostName(const std::string& hostName) { m_HostName = hostName; }

            inline int64_t GetAppInitTime() const { return m_AppInitTime; }
            void SetAppInitTime(int64_t initTime) { m_AppInitTime = initTime; }

            inline const std::string& GetPassphrase() const noexcept { return m_cipherPassphrase; }
            inline void SetPassphrase(const std::string& passphrase) noexcept { m_cipherPassphrase = passphrase; }

        protected:
            bool                m_bNetwork{ true };
            ServerTransport::NETWORK_TYPE m_NetworkType{ ServerTransport::NETWORK_TYPE::NETWORK_UDP };
            int64_t             m_Port{ 1235 };
            int64_t             m_DatagramSize{ 65507 };
            std::string         m_BindInterface;
            std::string         m_HostName;
            int64_t             m_AppInitTime{};
            std::string         m_cipherPassphrase;
        };

        ServerTransportImpl();
        virtual ~ServerTransportImpl();

    public:
        virtual Result Start(const ServerInitParameters& params) override;
        virtual Result Shutdown() override;

        virtual size_t GetActiveConnectionCount() const noexcept override;
        virtual bool   IsSessionActive(SessionHandle session) const noexcept override;
        virtual Result Disconnect(SessionHandle session) noexcept override;
        virtual Result DisconnectAllSessions() noexcept override;

        void NewClientSessionCreated(Session* session) noexcept;

        virtual Result SendVideoInit(SessionHandle session, const char* codec, StreamID streamID, InitID initID,
                                     const NSize& streamResolution, const NRect& viewport, uint32_t bitDepth,
                                     bool stereoscopic, bool foveated, const void* initBlock, size_t initBlockSize) override;
        virtual Result SendVideoFrame(SessionHandle session, StreamID streamID, const TransmittableVideoFrame& frame) override;

        virtual Result SendAudioInit(SessionHandle session, const char* codec, StreamID streamID, InitID initID,
                                     uint32_t channels, uint32_t layout, NAudioFormat format, uint32_t samplingRate,
                                     const void* initBlock, size_t initBlockSize) override;
        virtual Result SendAudioBuffer(SessionHandle session, StreamID streamID, const TransmittableAudioBuffer& buf) override;

        virtual Result SendControllerEvent(const char* controlID, const NCtlEvent* pEvent) override;

        virtual Result SetCursor(const Cursor& cursor) override;
        virtual Result MoveCursor(float x, float y) override;
        virtual Result HideCursor() override;

        virtual Result SendApplicationMessage(SessionHandle session, const void* msg, size_t size) override;
        virtual Result SetSessionSecurity(SessionHandle session, const char* cipherPassphrase) override;

        // ReceiverCallback
        virtual void OnMessageReceived(Session* session, Channel channel, int msgID,
                                       const void* message, size_t messageSize) override;
        virtual void OnTerminate(Session* session, ReceiverCallback::TerminationReason reason) override;

        // OnFillOptionsCallback
        virtual transport_common::Result OnFillOptions(bool discovery, Session* session, void* options) override;

        // OnClientConnectCallback
        virtual transport_common::Result OnDiscovery(Session* session) override;
        virtual transport_common::Result OnClientConnected(Session* session) override;
        virtual bool AuthorizeDiscoveryRequest(Session* session, const char* deviceID) override;
        virtual bool AuthorizeConnectionRequest(Session* session, const char* deviceID) override;

    protected:
        void OnServiceStart(Session* session, const void* msg, size_t len, Subscriber::Ptr pSubscriber);
        void OnServiceStop(Session* session);
        void OnServiceUpdate(Session* session, const void* msg, size_t len, Subscriber::Ptr pSubscriber);
        void OnServiceStatLatency(Session* session, const void* msg, size_t len);
        void StopStreaming();
        void OnServiceMessage(Session* session, uint8_t opcode, const void* msg, size_t len, Subscriber::Ptr pSubscriber);
        void OnSensorsInMessage(Session* session, uint8_t opcode, const void* msg, size_t len, Subscriber::Ptr pSubscriber);
        void OnVideoOutMessage(Session* session, uint8_t opcode, const void* msg, size_t len, Subscriber::Ptr pSubscriber);
        void OnAudioOutMessage(Session* session, uint8_t opcode, const void* msg, size_t len, Subscriber::Ptr pSubscriber);
        void ProcessMessage(Session* session, Channel channel, int msgID, const void* message, size_t messageSize, Subscriber::Ptr pSubscriber);
        void TransmitMessageToAllSubscribers(Channel channel, const void* msg, size_t msgLen);

        bool CreateSubscriber(Session* session);
        bool AddSubscriber(Session* session, Subscriber::Ptr pSubscriber);
        Subscriber::Ptr FindSubscriber(Session* session) const;
        bool DeleteSubscriber(Session* session, ServerTransport::ConnectionManagerCallback::DisconnectReason reason);

        std::shared_ptr<NCipher> FindCipherForSession(SessionHandle session);
        void CleanupExpiredSessionIDs();
        void ForceKeyFrame(Session* session, const void* msg, size_t len, Subscriber::Ptr pSubscriber);

        class SessionSecurityParams
        {
        public:
            SessionSecurityParams() : m_CreationTime(time(nullptr)) {}
            SessionSecurityParams(std::shared_ptr<NCipher> pCipher) : m_pCipher(pCipher), m_CreationTime(time(nullptr)) {}
            std::shared_ptr<NCipher> GetCipher() const { return m_pCipher; }
            time_t GetCreationTime() const { return m_CreationTime; }
        private:
            std::shared_ptr<NCipher> m_pCipher;
            time_t m_CreationTime;
        };
        typedef std::map<SessionHandle, SessionSecurityParams> SessionToCipherMap;
        SessionToCipherMap m_Ciphers;

        void SessionMonitorLoop();
        static npts HighPrecisionClock();
        bool Decrypt(Session* session, Channel channel, int msgID,
                     const void* message, size_t messageSize, Subscriber::Ptr pSubscriber);

        // Discovery/connection callbacks (called by ServerImpl)
        ServerTransport::ConnectionManagerCallback::ClientAction OnDiscoveryRequest(const char* clientID);
        ServerTransport::ConnectionManagerCallback::ClientAction OnConnectionRequest(
            Session* session, const char* clientID,
            ServerTransport::ConnectionManagerCallback::ClientRole role);

        std::thread         m_SessionMonitorThread;
        std::atomic<bool>   m_SessionMonitorRunning{ false };

    private:
        typedef std::map<Session*, Subscriber::Ptr> Subscribers;
        typedef std::map<SessionHandle, Session*> Sessions;
        typedef std::unordered_map<int, npts> MsgID2TimeMap;

        mutable std::recursive_mutex              m_Guard;
        mutable std::recursive_mutex              m_KeyFrameGuard;
        ServerInitParametersNimbus      m_InitParams;
        Subscribers                     m_Subscribers;
        Sessions                        m_Sessions;
        std::shared_ptr<ServerImpl>     m_pServer;
        Session::Ptr                    m_pDiscoverySession;
        bool                            m_Initialized{ false };
        bool                            m_Stop{ false };
        MsgID2TimeMap                   m_DecryptorSubmissionTimestamps;
        float                           m_CurrentFrameRate = 0.0f;
        int64_t                         m_CurrentBitrate = 0;
        NSize                           m_CurrentResolution = { 0, 0 };
        npts                            m_AverageSensorFreq = 0;
        npts                            m_AverageSensorProcTime = 0;
        npts                            m_LastSensorTime = 0;
        int64_t                         m_SensorDataCount = 0;
    };

} // namespace nsdk::transport_nimbus

// MIT License — Copyright (c) 2025 NimbusPlay
//
// ServerApp — Server application base class
//
// AMD ref: samples/RemoteDesktopServer/RemoteDesktopServer.h
// AMD pattern (followed 1:1):
//   - Implements ConnectionManagerCallback ONLY
//   - Delegates VideoSenderCallback, VideoStatsCallback, AudioSenderCallback to AVStreamer
//   - Owns all pipeline components: transport, capture, encoder, adapters, output, QoS, controllers
//   - AVStreamer holds refs to pipeline components, owns capture threads

#pragma once

#include "ServerConfig.h"
#include "AVStreamer.h"
#include "SessionManager.h"

#include "sdk/transports/transport-common/ServerTransport.h"
#ifndef _WIN32
#include "sdk/transports/transport-nimbus/ServerTransportImpl.h"
#endif
#include "sdk/transports/transport-webrtc/WebRTCServerTransportImpl.h"
#include "sdk/transports/transport-webrtc/WebRTCServerInitParams.h"
#include "sdk/transports/transport-webrtc/SignalingHandler.h"
#include "sdk/video/encoders/VideoEncodeEngine.h"
#include "sdk/video/NvFBCCapture.h"
#include "sdk/video/MonoscopicVideoOutput.h"
#include "sdk/video/VideoTransmitterAdapter.h"
#include "sdk/audio/AudioOutput.h"
#include "sdk/audio/AudioTransmitterAdapter.h"
#include "sdk/audio/encoders/AudioEncodeEngine.h"
#include "sdk/controllers/server/ControllerManagerSvr.h"
#include "sdk/util/QoS/QoS.h"
#include "sdk/util/seat/SeatState.h"

#include <atomic>
#include <chrono>
#include <string>
#include <memory>
#include <mutex>
#include <set>
#include <cstdint>

namespace nsdk
{
    // AMD pattern: ServerApp implements ONLY ConnectionManagerCallback.
    // Video/audio/stats callbacks go to AVStreamer.
    class ServerApp :
        public transport_common::ServerTransport::ConnectionManagerCallback
    {
    public:
        typedef std::unique_ptr<ServerApp> Ptr;

        enum class EStatus
        {
            OK,
            FAIL,
            SKIP
        };

    protected:
        ServerApp();

    public:
        virtual ~ServerApp() = default;

        virtual EStatus Init(int argc = 0, const char** argv = nullptr);
        virtual void Terminate();

        virtual bool RunServer();

        virtual void ShutdownRunningServer();

        // Capture self-test entry point (used by main when --selftest is set).
        // Runs the real capture->NVENC path for m_config.selfTestSeconds with
        // no WebRTC client and prints the result. Returns true if frames flowed.
        bool RunCaptureSelfTest();

        // True when --selftest N (N>0) was passed: main runs the self-test
        // instead of the browser wait loop.
        bool IsSelfTestMode() const noexcept { return m_config.selfTestSeconds > 0.0; }

    protected:
        // ── Lifecycle hooks (overridden by platform subclasses) ──────────────
        virtual bool OnAppInit();
        virtual void OnAppTerminate();

        virtual bool InitVideoCapture();
        virtual void TerminateVideoCapture();

        virtual bool InitAudioCapture();
        virtual void TerminateAudioCapture();

        virtual bool InitVideoCodec();
        virtual void TerminateVideoCodec();

        virtual bool InitAudioCodec();
        virtual void TerminateAudioCodec();

        virtual bool InitNetwork();
        virtual void TerminateNetwork();

        virtual bool InitStreamer();
        virtual void TerminateStreamer();

        virtual bool InitControllers();
        virtual void TerminateControllers();

        void ParseCommandLine(int argc, const char** argv);

        // Game seat: forwards seat state changes to the client and, once the
        // title has exited, closes the seat for good. Called from the run loop.
        void PollSeatState();

        // ── ConnectionManagerCallback ONLY (AMD 1:1) ────────────────────────
        ClientAction OnDiscoveryRequest(const char* clientID) override;
        ClientAction OnConnectionRequest(transport_common::SessionHandle session, const char* clientID, ClientRole role) override;
        void OnClientSubscribed(transport_common::SessionHandle session) override;
        void OnClientDisconnected(transport_common::SessionHandle session, DisconnectReason reason) override;

    protected:
        // AMD pattern: SessionClientBinding for tracking active sessions
        struct SessionClientBinding
        {
            typedef std::set<SessionClientBinding> Set;

            transport_common::SessionHandle session;
            std::string clientID;

            SessionClientBinding(transport_common::SessionHandle s, const char* id)
                : session(s), clientID(id) {}

            bool operator<(const SessionClientBinding& other) const noexcept
            {
                return clientID < other.clientID;
            }
        };

    protected:
        mutable std::recursive_mutex                                  m_guard;

        ServerConfig                                        m_config;
        uint16_t                                            m_port = 1235;
        bool                                                m_initialized = false;
        size_t                                              m_maxConcurrentConnections = 1;

        SessionClientBinding::Set                           m_activeSessions;

        // Transport
        transport_common::ServerTransport::Ptr              m_transport;

        // WebRTC signaling handler (only used when transport = "webrtc")
        std::unique_ptr<transport_webrtc::SignalingHandler>  m_signalingHandler;

        // Video pipeline (AMD pattern: owned by ServerApp, refs held by AVStreamer)
        video::VideoEncodeEngine::Ptr                       m_videoEncoder;
        video::VideoTransmitterAdapter::Ptr                 m_videoTransmitterAdapter;
        std::unique_ptr<video::MonoscopicVideoOutput>       m_videoOutput;
        transport_common::VideoStreamDescriptor             m_videoStreamDescriptor;

        // Audio pipeline
        audio::AudioEncodeEngine::Ptr                       m_audioEncoder;
        audio::TransmitterAdapter::Ptr                      m_audioTransmitterAdapter;
        audio::AudioOutput::Ptr                             m_audioOutput;
        transport_common::AudioStreamDescriptor             m_audioStreamDescriptor;

        // QoS
        util::QoS::Ptr                                      m_qos;

        // AVStreamer (AMD pattern: separate class for A/V pump + callbacks)
        AVStreamer::Ptr                                     m_avStreamer;
        bool                                                m_avStreamerInitialized = false;

        // Controllers
        ctls::svr::ControllerManager::Ptr                   m_controllerManager;

        // Session manager (game launch/stop lifecycle via systemd)
        // AMD pattern: RemoteDesktopServer inlines this in m_ActiveSessions.
        // We factor it out for testability. Interface maps 1:1 to AMD callbacks.
        std::unique_ptr<SessionManager>                     m_sessionManager;

        // Game seat (run-loop thread only, except m_seatClosed)
        util::seat::SeatState                               m_seatState = util::seat::SeatState::UNKNOWN;
        std::chrono::steady_clock::time_point               m_seatExitedAt{};
        std::chrono::steady_clock::time_point               m_lastSeatPoll{};
        std::atomic<bool>                                   m_seatClosed{false};
    };

} // namespace nsdk

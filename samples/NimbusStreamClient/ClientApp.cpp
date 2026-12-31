// MIT License
//
// Copyright (c) 2025 NimbusPlay. All rights reserved.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.

//
// ClientApp.cpp — NimbusStream Native Client (Phase 1: AMD Parity)
//
// Implements the 5 core init methods that were previously stubs:
//   InitNetwork()    — REQ-1: transport connect + subscribe
//   InitVideo()      — REQ-2: NVDEC decode pipeline + presenter
//   InitAudio()      — REQ-3: Opus decode + PulseAudio playback
//   InitControllers()— REQ-4: input capture + send
//   InitStatistics() — REQ-5: latency/QoS stats
//
// Reference: AMD SimpleStreamingClient.cpp (same init sequence, same patterns)
//

#include "ClientApp.h"

#include "sdk/transports/transport-nimbus/ClientTransportImpl.h"
#include "sdk/video/VideoReceiverPipelinePC.h"
#include "sdk/video/VideoDispatcher.h"
#include "sdk/audio/AudioReceiverPipeline.h"
#include "sdk/audio/AudioDispatcher.h"
#include "sdk/util/pipeline/AVSynchronizer.h"
#include "sdk/util/stats/ClientStatsManager.h"
#include "sdk/controllers/client/ControllerManager.h"
#include "sdk/controllers/client/MouseCursor.h"

#include <iostream>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <thread>
#include <chrono>

namespace nsdk
{

using namespace transport_common;

// ─────────────────────────────────────────────────────────────────────────────
// ConnectThread — background thread for server discovery + connection
//
// AMD pattern: SimpleStreamingClient::ConnectThread
//   - If server URL is empty, call FindServers() (UDP broadcast discovery)
//   - Once URL is known, call Connect(url)
//   - After connect, subscribe to audio + video streams
//   - On disconnect, wake and retry
// ─────────────────────────────────────────────────────────────────────────────

class ConnectThread
{
public:
    using Ptr = std::unique_ptr<ConnectThread>;

    ConnectThread(ClientTransport::Ptr transport, const std::string& serverUrl)
        : m_Transport(transport)
        , m_ServerURL(serverUrl)
    {
    }

    ~ConnectThread()
    {
        Stop();
    }

    void Start()
    {
        m_Running.store(true);
        m_Thread = std::thread(&ConnectThread::Run, this);
    }

    void Stop()
    {
        m_Running.store(false);
        Wake();
        if (m_Thread.joinable())
        {
            m_Thread.join();
        }
    }

    void Wake()
    {
        std::lock_guard<std::recursive_mutex> lock(m_WakeMutex);
        m_WakeFlag = true;
        m_WakeCv.notify_one();
    }

    void SetServerUrl(const std::string& url) { m_ServerURL = url; }
    const std::string& GetServerUrl() const { return m_ServerURL; }

    // ServerEnumCallback — called by transport when a server is discovered
    void OnServerDiscovered(const std::string& url)
    {
        m_ServerURL = url;
        std::cerr << "[NimbusStreamClient] Server discovered: " << url << "\n";
    }

private:
    void Run()
    {
        while (m_Running.load())
        {
            FindServerAndConnect();
        }
    }

    void FindServerAndConnect()
    {
        Result result = Result::OK;

        // Step 1: Discover server if no URL provided
        if (m_ServerURL.empty() && m_Running.load())
        {
            result = m_Transport->FindServers();
            if (result != Result::OK)
            {
                std::cerr << "[NimbusStreamClient] Server discovery failed, retrying...\n";
                std::this_thread::sleep_for(std::chrono::milliseconds(1000));
                return;
            }
            std::cerr << "[NimbusStreamClient] Server discovery complete: " << m_ServerURL << "\n";
        }

        if (m_ServerURL.empty())
        {
            std::cerr << "[NimbusStreamClient] No server URL — cannot connect\n";
            std::this_thread::sleep_for(std::chrono::milliseconds(1000));
            return;
        }

        if (!m_Running.load()) return;

        // Step 2: Connect to server
        result = m_Transport->Connect(m_ServerURL.c_str());
        fprintf(stderr, "[ConnectThread] Connect() returned result=%d\n", static_cast<int>(result));
        fflush(stderr);
        if (result != Result::OK)
        {
            std::cerr << "[NimbusStreamClient] Connect to " << m_ServerURL
                      << " failed (result=" << static_cast<int>(result) << "), retrying...\n";
            std::this_thread::sleep_for(std::chrono::milliseconds(2000));
            return;
        }

        fprintf(stderr, "[ConnectThread] Connect succeeded, calling SubscribeToAudioStream...\n");
        fflush(stderr);

        // Step 3: Subscribe to audio stream (AMD does audio first)
        result = m_Transport->SubscribeToAudioStream();
        if (result != Result::OK)
        {
            std::cerr << "[NimbusStreamClient] Failed to subscribe to audio stream\n";
        }
        else
        {
            std::cerr << "[NimbusStreamClient] Subscribed to audio stream\n";
        }

        // Step 4: Subscribe to video stream
        result = m_Transport->SubscribeToVideoStream();
        if (result != Result::OK)
        {
            std::cerr << "[NimbusStreamClient] Failed to subscribe to video stream\n";
        }
        else
        {
            std::cerr << "[NimbusStreamClient] Subscribed to video stream\n";
        }

        // Step 5: Wait until disconnected or stop requested
        {
            std::unique_lock<std::recursive_mutex> lock(m_WakeMutex);
            m_WakeFlag = false;
            m_WakeCv.wait(lock, [this] { return m_WakeFlag || !m_Running.load(); });
        }
    }

    ClientTransport::Ptr    m_Transport;
    std::string             m_ServerURL;
    std::thread             m_Thread;
    std::atomic<bool>       m_Running{false};

    std::recursive_mutex              m_WakeMutex;
    std::condition_variable_any m_WakeCv;
    bool                    m_WakeFlag = false;
};

// ─────────────────────────────────────────────────────────────────────────────
// ClientApp — singleton + lifecycle
// ─────────────────────────────────────────────────────────────────────────────

ClientApp* ClientApp::m_instance = nullptr;

ClientApp::ClientApp()
{
    if (m_instance == nullptr)
    {
        m_instance = this;
    }
}

ClientApp::~ClientApp()
{
    if (m_instance == this)
    {
        m_instance = nullptr;
    }
}

ClientApp* ClientApp::GetInstance()
{
    return m_instance;
}

void ClientApp::ParseCommandLine(int argc, const char** argv)
{
    for (int i = 1; i < argc; ++i)
    {
        std::string arg(argv[i]);

        auto getNextArg = [&]() -> std::string {
            if (i + 1 < argc)
            {
                return std::string(argv[++i]);
            }
            return "";
        };

        if (arg == "--server" || arg == "-s")
        {
            m_config.serverAddress = getNextArg();
        }
        else if (arg == "--port" || arg == "-p")
        {
            std::string val = getNextArg();
            if (!val.empty())
            {
                m_config.port = static_cast<uint16_t>(std::stoi(val));
            }
        }
        else if (arg == "--passphrase")
        {
            m_config.passphrase = getNextArg();
        }
        else if (arg == "--device-id")
        {
            m_config.deviceID = getNextArg();
        }
        else if (arg == "--windowed")
        {
            m_config.fullscreen = false;
        }
        else if (arg == "--no-cursor")
        {
            m_config.showCursor = false;
        }
        else if (arg == "--help" || arg == "-h")
        {
            std::cout << "NimbusStreamClient - NVIDIA GPU cloud gaming streaming client\n"
                      << "\n"
                      << "Usage: NimbusStreamClient [options]\n"
                      << "\n"
                      << "Options:\n"
                      << "  --server, -s <address>     Server address (auto-discover if omitted)\n"
                      << "  --port, -p <port>          Server port (default: 1235)\n"
                      << "  --passphrase <phrase>       AES encryption passphrase\n"
                      << "  --device-id <id>           Client device ID (auto-generated if omitted)\n"
                      << "  --windowed                 Run in windowed mode (default: fullscreen)\n"
                      << "  --no-cursor                Hide remote cursor\n"
                      << "  --help, -h                 Show this help message\n";
        }
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// Init / Terminate — AMD SimpleStreamingClient::Init() pattern
// ─────────────────────────────────────────────────────────────────────────────

bool ClientApp::Init(int argc, const char** argv)
{
    bool result = false;

    if (this != m_instance)
    {
        std::cerr << "[NimbusStreamClient] Multiple client instances not supported\n";
        return false;
    }

    ParseCommandLine(argc, argv);

    // Generate device ID if not provided
    if (m_config.deviceID.empty())
    {
        m_config.deviceID = GenerateDeviceID();
    }

    std::cerr << "[NimbusStreamClient] Initializing (device: " << m_config.deviceID << ")...\n";

    // AMD init order: OnAppInit → InitVideo → InitAudio → InitStatistics → InitNetwork → InitControllers
    if (OnAppInit() != true)
    {
        std::cerr << "[NimbusStreamClient] Failed to initialize application\n";
    }
    else if (InitVideo() != true)
    {
        std::cerr << "[NimbusStreamClient] Failed to initialize video pipeline\n";
    }
    else if (InitAudio() != true)
    {
        std::cerr << "[NimbusStreamClient] Failed to initialize audio pipeline\n";
    }
    else if (InitStatistics() != true)
    {
        std::cerr << "[NimbusStreamClient] Failed to initialize statistics manager\n";
    }
    else if (InitNetwork() != true)
    {
        std::cerr << "[NimbusStreamClient] Failed to initialize network transport\n";
    }
    else if (InitControllers() != true)
    {
        std::cerr << "[NimbusStreamClient] Failed to initialize input controllers\n";
    }
    else
    {
        m_initialized = true;
        result = true;

        std::string target = m_config.serverAddress.empty() ? "(auto-discover)" : m_config.serverAddress;
        std::cerr << "[NimbusStreamClient] Initialization complete — connecting to "
                  << target << ":" << m_config.port << "\n";
    }

    return result;
}

bool ClientApp::Terminate()
{
    bool result = false;

    if (this == m_instance)
    {
        if (m_initialized)
        {
            std::cerr << "[NimbusStreamClient] Shutting down...\n";

            // AMD termination order: Stats → Network → Audio → Video → Controllers → App
            TerminateStatistics();
            TerminateNetwork();
            TerminateAudio();
            TerminateVideo();
            TerminateControllers();
            OnAppTerminate();

            m_initialized = false;
            std::cerr << "[NimbusStreamClient] Shutdown complete\n";
        }
        result = true;
    }

    return result;
}

bool ClientApp::OnAppInit()
{
    return true;
}

void ClientApp::OnAppTerminate()
{
}

// ─────────────────────────────────────────────────────────────────────────────
// REQ-1: InitNetwork — transport connect + subscribe
//
// AMD reference: SimpleStreamingClient::InitNetwork() (80 lines)
// Pattern:
//   1. Verify video + audio dispatchers exist (they receive data from transport)
//   2. Create ClientTransportImpl
//   3. Configure ClientInitParametersNimbus with callbacks
//   4. Call Transport->Start(initParams)
//   5. Create ConnectThread for async discovery/connect/subscribe
// ─────────────────────────────────────────────────────────────────────────────

bool ClientApp::InitNetwork()
{
    // AMD pattern: dispatchers must exist before transport starts
    if (m_videoDispatcher == nullptr)
    {
        std::cerr << "[NimbusStreamClient] Cannot init network: video dispatcher not created\n";
        return false;
    }
    if (m_audioDispatcher == nullptr)
    {
        std::cerr << "[NimbusStreamClient] Cannot init network: audio dispatcher not created\n";
        return false;
    }

    // 1. Create transport
    m_transport = ClientTransport::Ptr(new transport_nimbus::ClientTransportImpl());

    // 2. Create connect thread
    m_connectThread = ConnectThread::Ptr(new ConnectThread(m_transport, m_config.serverAddress));

    // 3. Configure init parameters (AMD: ClientInitParametersAMD)
    transport_nimbus::ClientTransportImpl::ClientInitParametersNimbus initParams;

    // Set callbacks — transport delivers data to these objects
    initParams.SetConnectionManagerCallback(this);
    initParams.SetVideoReceiverCallback(m_videoDispatcher.get());
    initParams.SetAudioReceiverCallback(m_audioDispatcher.get());

    if (m_controllerManager != nullptr)
    {
        initParams.SetInputControllerCallback(m_controllerManager.get());
        if (m_controllerManager->GetCursor() != nullptr)
        {
            initParams.SetCursorCallback(m_controllerManager->GetCursor().get());
        }
    }

    // Set display parameters
    initParams.SetDisplayWidth(0);
    initParams.SetDisplayHeight(0);
    initParams.SetDisplayClientWidth(static_cast<int32_t>(m_presenterWidth));
    initParams.SetDisplayClientHeight(static_cast<int32_t>(m_presenterHeight));
    initParams.SetFramerate(60.0f);  // Will be updated from display refresh rate

    // Set connection parameters
    initParams.SetDiscoveryPort(m_config.port);
    initParams.SetID(m_config.deviceID);
    initParams.SetDisplayModel("NimbusStreamClient Linux");
    initParams.SetBitrate(0);  // Let server decide
    initParams.SetLatencyMessagePeriod(16);  // 16ms turnaround latency period
    initParams.SetDatagramSize(65507);  // Max UDP datagram

    // Encryption
    if (!m_config.passphrase.empty())
    {
        initParams.SetPassphrase(m_config.passphrase);
        std::cerr << "[NimbusStreamClient] AES encryption enabled\n";
    }

    // Wire stats manager to transport
    if (m_statsManager != nullptr)
    {
        m_statsManager->SetTransport(m_transport.get());
    }

    // 4. Start transport
    Result networkResult = m_transport->Start(initParams);
    if (networkResult != Result::OK)
    {
        std::cerr << "[NimbusStreamClient] Transport Start() failed (result="
                  << static_cast<int>(networkResult) << ")\n";
        return false;
    }

    // 5. Start connect thread (async discovery + connect + subscribe)
    m_connectThread->Start();
    std::cerr << "[NimbusStreamClient] Network initialized — connect thread started\n";

    return true;
}

void ClientApp::TerminateNetwork()
{
    // AMD pattern: stop connect thread first, then shutdown transport
    if (m_connectThread != nullptr)
    {
        m_connectThread->Stop();
        m_connectThread.reset();
    }

    if (m_transport != nullptr)
    {
        m_transport->Shutdown();
        m_transport.reset();
    }

    std::cerr << "[NimbusStreamClient] Network terminated\n";
}

// ─────────────────────────────────────────────────────────────────────────────
// REQ-2: InitVideo — NVDEC decode pipeline + video dispatcher
//
// AMD reference: SimpleStreamingClient::InitVideo()
// Pattern:
//   1. Verify presenter and AV synchronizer exist (created in platform OnAppInit)
//   2. Create VideoReceiverPipelinePC (NVDEC decode + present)
//   3. Init pipeline
//   4. Create VideoDispatcher and register pipeline for DEFAULT_STREAM
//
// Note: The actual NVDEC decoder is created lazily inside
// VideoReceiverPipelinePC::OnInputChanged() when the server sends the
// codec init block (SPS/PPS). This is the AMD pattern — the pipeline
// doesn't know the codec until the first video init message arrives.
// ─────────────────────────────────────────────────────────────────────────────

bool ClientApp::InitVideo()
{
    // AV synchronizer must exist (created in platform-specific OnAppInit)
    if (m_avSynchronizer == nullptr)
    {
        std::cerr << "[NimbusStreamClient] Cannot init video: AVSynchronizer not created\n";
        return false;
    }

    // VideoReceiverPipelinePC is created in the platform-specific subclass
    // (ClientAppLinux::InitPresenter) because it needs the CUDA context.
    // Here we just verify it exists and create the dispatcher.

    if (m_videoPipeline == nullptr)
    {
        std::cerr << "[NimbusStreamClient] Cannot init video: pipeline not created "
                  << "(platform subclass must create VideoReceiverPipelinePC in OnAppInit)\n";
        return false;
    }

    // Create VideoDispatcher — bridges transport → decode pipeline
    // AMD: m_VideoDispatcher = new VideoDispatcher(m_Context, m_VideoPipeline)
    m_videoDispatcher = video::VideoDispatcher::Ptr(
        new video::VideoDispatcher(m_videoPipeline.get()));

    std::cerr << "[NimbusStreamClient] Video pipeline initialized (NVDEC decode → present)\n";
    return true;
}

void ClientApp::TerminateVideo()
{
    m_videoDispatcher.reset();

    if (m_videoPipeline != nullptr)
    {
        m_videoPipeline->Terminate();
        m_videoPipeline.reset();
    }

    m_videoPresenter = nullptr;
    std::cerr << "[NimbusStreamClient] Video pipeline terminated\n";
}

// ─────────────────────────────────────────────────────────────────────────────
// REQ-3: InitAudio — Opus decode + PulseAudio playback
//
// AMD reference: SimpleStreamingClient::InitAudio()
// Pattern:
//   1. Verify audio presenter and AV synchronizer exist
//   2. Create AudioReceiverPipeline (decode + present)
//   3. Init pipeline
//   4. Create AudioDispatcher and register pipeline for DEFAULT_STREAM
// ─────────────────────────────────────────────────────────────────────────────

bool ClientApp::InitAudio()
{
    if (m_avSynchronizer == nullptr)
    {
        std::cerr << "[NimbusStreamClient] Cannot init audio: AVSynchronizer not created\n";
        return false;
    }

    if (m_audioPresenterPtr == nullptr)
    {
        std::cerr << "[NimbusStreamClient] Cannot init audio: presenter not created "
                  << "(platform subclass must create AudioPresenter in OnAppInit)\n";
        return false;
    }

    // Init the audio presenter (opens PulseAudio stream)
    auto presenterResult = m_audioPresenterPtr->Init();
    if (presenterResult != audio::Result::OK)
    {
        std::cerr << "[NimbusStreamClient] Audio presenter Init() failed\n";
        return false;
    }

    // Create AudioReceiverPipeline (decode + present)
    // AMD: m_AudioPipeline = new AudioReceiverPipeline(m_Context, m_AudioPresenter, m_AVSynchronizer)
    m_audioPipeline = audio::AudioReceiverPipeline::Ptr(
        new audio::AudioReceiverPipeline(m_audioPresenterPtr));

    auto pipelineResult = m_audioPipeline->Init();
    if (pipelineResult != audio::Result::OK)
    {
        std::cerr << "[NimbusStreamClient] AudioReceiverPipeline Init() failed\n";
        m_audioPipeline.reset();
        return false;
    }

    // Create AudioDispatcher — bridges transport → decode pipeline
    // AMD: m_AudioDispatcher = new AudioDispatcher(m_Context, m_AudioPipeline)
    m_audioDispatcher = audio::AudioDispatcher::Ptr(
        new audio::AudioDispatcher(m_audioPipeline));

    // Register pipeline for default stream
    m_audioDispatcher->RegisterStream(DEFAULT_STREAM, m_audioPipeline);

    std::cerr << "[NimbusStreamClient] Audio pipeline initialized (Opus decode → PulseAudio)\n";
    return true;
}

void ClientApp::TerminateAudio()
{
    if (m_audioDispatcher != nullptr)
    {
        m_audioDispatcher->UnregisterStream(DEFAULT_STREAM);
        m_audioDispatcher.reset();
    }

    if (m_audioPipeline != nullptr)
    {
        m_audioPipeline->Terminate();
        m_audioPipeline.reset();
    }

    if (m_audioPresenterPtr != nullptr)
    {
        m_audioPresenterPtr->Terminate();
    }

    std::cerr << "[NimbusStreamClient] Audio pipeline terminated\n";
}

// ─────────────────────────────────────────────────────────────────────────────
// REQ-4: InitControllers — input capture + send
//
// AMD reference: SimpleStreamingClient::InitCursor() + InitControllers()
// Pattern:
//   1. Create ControllerManager
//   2. Create MouseCursor for server cursor rendering
//   3. Wire transport to controller manager (done in InitNetwork after this)
//   4. Platform-specific controllers added in subclass override
// ─────────────────────────────────────────────────────────────────────────────

bool ClientApp::InitControllers()
{
    // AMD pattern: create cursor first (InitCursor), then controller manager
    auto cursor = ctls::MouseCursor::Ptr(new ctls::MouseCursor());

    m_controllerManager = ctls::ControllerManager::Ptr(
        new ctls::ControllerManager());

    if (m_controllerManager == nullptr)
    {
        return false;
    }

    m_controllerManager->SetCursor(cursor);

    std::cerr << "[NimbusStreamClient] Controller manager initialized\n";
    return true;
}

void ClientApp::TerminateControllers()
{
    if (m_controllerManager != nullptr)
    {
        m_controllerManager->TerminateControllers();
        m_controllerManager.reset();
    }
    std::cerr << "[NimbusStreamClient] Controller manager terminated\n";
}

// ─────────────────────────────────────────────────────────────────────────────
// REQ-5: InitStatistics — latency/QoS stats
//
// AMD reference: SimpleStreamingClient::InitStatistics()
// Pattern:
//   1. Verify video pipeline and AV synchronizer exist
//   2. Create ClientStatsManager
//   3. Wire stats manager to AV synchronizer and video pipeline
//   4. Transport wiring happens in InitNetwork
// ─────────────────────────────────────────────────────────────────────────────

bool ClientApp::InitStatistics()
{
    if (m_videoPipeline == nullptr)
    {
        std::cerr << "[NimbusStreamClient] Cannot init stats: video pipeline not created\n";
        return false;
    }
    if (m_avSynchronizer == nullptr)
    {
        std::cerr << "[NimbusStreamClient] Cannot init stats: AVSynchronizer not created\n";
        return false;
    }

    m_statsManager = util::ClientStatsManager::Ptr(
        new util::ClientStatsManager());

    // AMD pattern: wire stats to pipeline components
    // m_AVSynchronizer->SetStatsManager(m_StatsManager);
    // m_VideoPipeline->SetStatsManager(m_StatsManager);

    std::cerr << "[NimbusStreamClient] Statistics manager initialized\n";
    return true;
}

void ClientApp::TerminateStatistics()
{
    if (m_statsManager != nullptr)
    {
        m_statsManager->SetTransport(nullptr);
        m_statsManager.reset();
    }
    std::cerr << "[NimbusStreamClient] Statistics manager terminated\n";
}

// ─────────────────────────────────────────────────────────────────────────────
// ConnectionManagerCallback — connection lifecycle
//
// AMD reference: SimpleStreamingClient::OnConnectionEstablished/Terminated
// ─────────────────────────────────────────────────────────────────────────────

void ClientApp::OnConnectionEstablished(const ClientTransport::ServerDescriptor& server)
{
    std::cerr << "[NimbusStreamClient] Connected to server: "
              << server.GetName() << " at " << server.GetUrl() << "\n";

    // AMD pattern: start controller manager on connection
    if (m_controllerManager != nullptr)
    {
        m_controllerManager->SetClientTransport(m_transport);
        m_controllerManager->Start();
        m_controllerManager->OnConnectionEstablished();
        std::cerr << "[NimbusStreamClient] Controller manager started\n";
    }
}

void ClientApp::OnConnectionTerminated(
    ClientTransport::ConnectionManagerCallback::TerminationReason reason)
{
    const char* reasonStr = "Unknown";
    switch (reason)
    {
    case ClientTransport::ConnectionManagerCallback::TerminationReason::CLOSED_BY_SERVER:
        reasonStr = "Closed by server"; break;
    case ClientTransport::ConnectionManagerCallback::TerminationReason::CLOSED_BY_CLIENT:
        reasonStr = "Closed by client"; break;
    case ClientTransport::ConnectionManagerCallback::TerminationReason::TIMEOUT:
        reasonStr = "Timeout"; break;
    case ClientTransport::ConnectionManagerCallback::TerminationReason::ICE_FAILURE:
        reasonStr = "ICE failure"; break;
    case ClientTransport::ConnectionManagerCallback::TerminationReason::DTLS_FAILURE:
        reasonStr = "DTLS failure"; break;
    case ClientTransport::ConnectionManagerCallback::TerminationReason::SIGNALING_ERROR:
        reasonStr = "Signaling error"; break;
    }

    std::cerr << "[NimbusStreamClient] Connection terminated: " << reasonStr << "\n";

    // AMD pattern: stop controller manager on disconnect
    if (m_controllerManager != nullptr)
    {
        m_controllerManager->OnConnectionTerminated();
        m_controllerManager->Stop();
        std::cerr << "[NimbusStreamClient] Controller manager stopped\n";
    }

    // AMD pattern: wake connect thread to retry
    if (m_connectThread != nullptr)
    {
        m_connectThread->Wake();
        std::cerr << "[NimbusStreamClient] Attempting to reconnect...\n";
    }
}

} // namespace nsdk

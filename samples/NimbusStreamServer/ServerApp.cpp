// MIT License — Copyright (c) 2025 NimbusPlay
//
// ServerApp — Server application base class (Implementation)
//
// AMD ref: samples/RemoteDesktopServer/RemoteDesktopServer.cpp
// AMD pattern (followed 1:1):
//   - Init creates AVStreamer + ControllerManager early
//   - Init sequence: OnAppInit → VideoCapture → VideoCodec → AudioCapture → AudioCodec → Network → Streamer → Controllers
//   - Only ConnectionManagerCallback implemented here
//   - Video/audio/stats callbacks delegated to AVStreamer via transport callback registration

#include "ServerApp.h"

#include <iostream>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <cstdlib>
#include <thread>
#include <chrono>
#include <csignal>
#include <atomic>
#include <fstream>

namespace nsdk
{

using namespace transport_common;

static std::atomic<bool> g_shutdownRequested{false};

// Absolute ceiling for --resolution. The L40S-6Q vGPU profile documents a
// 7680x4320 maximum display resolution, which binds before NVENC's 8192x8192
// HEVC/AV1 limit on Ada. H.264's 4096x4096 NVENC ceiling is enforced per-codec
// at encoder init, because --codec may be parsed after --resolution.
static constexpr int32_t kMaxResolutionW = 7680;
static constexpr int32_t kMaxResolutionH = 4320;

// Strict "<w>x<h>" / "<w>,<h>" parse. Reports a reason instead of letting
// std::stoi throw an uncaught exception on non-numeric input.
static bool ParseResolutionArg(const std::string& val, int32_t& outW, int32_t& outH, std::string& error)
{
    auto sep = val.find('x');
    if (sep == std::string::npos) sep = val.find(',');
    if (sep == std::string::npos)
    {
        error = "expected <width>x<height>";
        return false;
    }

    auto parseDim = [](const std::string& s, int32_t& out) -> bool {
        if (s.empty()) return false;
        for (char c : s)
        {
            if (!std::isdigit(static_cast<unsigned char>(c))) return false;
        }
        try { out = std::stoi(s); } catch (...) { return false; }
        return true;
    };

    int32_t w = 0, h = 0;
    if (!parseDim(val.substr(0, sep), w) || !parseDim(val.substr(sep + 1), h))
    {
        error = "width and height must be positive whole numbers";
        return false;
    }
    if (w <= 0 || h <= 0)
    {
        error = "width and height must be greater than zero";
        return false;
    }
    if ((w % 2) != 0 || (h % 2) != 0)
    {
        error = "width and height must be even (4:2:0 chroma subsampling)";
        return false;
    }
    if (w > kMaxResolutionW || h > kMaxResolutionH)
    {
        error = "exceeds the " + std::to_string(kMaxResolutionW) + "x" +
                std::to_string(kMaxResolutionH) + " maximum";
        return false;
    }

    outW = w;
    outH = h;
    return true;
}

ServerApp::ServerApp()
{
}

void ServerApp::ParseCommandLine(int argc, const char** argv)
{
    for (int i = 1; i < argc; ++i)
    {
        std::string arg(argv[i]);
        auto getNextArg = [&]() -> std::string {
            if (i + 1 < argc) return std::string(argv[++i]);
            return "";
        };

        if (arg == "--port" || arg == "-p")
        {
            std::string val = getNextArg();
            if (!val.empty()) m_config.port = static_cast<uint16_t>(std::stoi(val));
        }
        else if (arg == "--codec" || arg == "-c")
        {
            std::string val = getNextArg();
            if (!val.empty())
            {
                std::transform(val.begin(), val.end(), val.begin(), [](unsigned char c) { return std::tolower(c); });
                m_config.videoCodec = val;
            }
        }
        else if (arg == "--bitrate" || arg == "-b")
        {
            std::string val = getNextArg();
            if (!val.empty()) m_config.videoBitrate = std::stoll(val);
        }
        else if (arg == "--fps" || arg == "-f")
        {
            std::string val = getNextArg();
            if (!val.empty()) m_config.fps = std::stoi(val);
        }
        else if (arg == "--max-fps")
        {
            std::string val = getNextArg();
            if (!val.empty()) m_config.maxFps = std::stoi(val);
        }
        else if (arg == "--max-resolution")
        {
            std::string val = getNextArg();
            std::string error;
            int32_t w = 0, h = 0;
            if (!val.empty() && ParseResolutionArg(val, w, h, error))
            {
                m_config.maxResolutionW = w;
                m_config.maxResolutionH = h;
            }
            else
            {
                std::cerr << "[NimbusStreamServer] Invalid --max-resolution \"" << val
                          << "\": " << error << ". Keeping "
                          << m_config.maxResolutionW << "x" << m_config.maxResolutionH << "\n";
            }
        }
        else if (arg == "--resolution" || arg == "-r")
        {
            std::string val = getNextArg();
            if (!val.empty())
            {
                std::string error;
                int32_t w = 0, h = 0;
                if (ParseResolutionArg(val, w, h, error))
                {
                    m_config.resolutionW = w;
                    m_config.resolutionH = h;
                }
                else
                {
                    std::cerr << "[NimbusStreamServer] Invalid --resolution \"" << val
                              << "\": " << error << ". Keeping "
                              << m_config.resolutionW << "x" << m_config.resolutionH << "\n";
                }
            }
        }
        else if (arg == "--passphrase")
        {
            std::string val = getNextArg();
            if (!val.empty()) { m_config.passphrase = val; m_config.encrypted = true; }
        }
        else if (arg == "--max-clients")
        {
            std::string val = getNextArg();
            if (!val.empty()) m_config.maxClients = static_cast<size_t>(std::stoi(val));
        }
        else if (arg == "--audio-codec")
        {
            std::string val = getNextArg();
            if (!val.empty())
            {
                std::transform(val.begin(), val.end(), val.begin(), [](unsigned char c) { return std::tolower(c); });
                m_config.audioCodec = val;
            }
        }
        else if (arg == "--target-pid")
        {
            std::string val = getNextArg();
            if (!val.empty()) m_config.targetPid = static_cast<uint32_t>(std::stoul(val));
        }
        else if (arg == "--gamepad-type" || arg == "--gamepad")
        {
            // Attachment target policy: auto | xbox | ds4 | dualsense.
            std::string val = getNextArg();
            if (!val.empty())
            {
                std::transform(val.begin(), val.end(), val.begin(), [](unsigned char c) { return std::tolower(c); });
                m_config.gamepadType = val;
            }
        }
        else if (arg == "--playstation-as")
        {
            const std::string val = getNextArg();
            m_config.playStationAsXbox = val != "native";
            if (val != "native" && val != "xbox")
                std::cerr << "[NimbusStreamServer] Unknown --playstation-as '" << val
                          << "'; using xbox\n";
        }
        else if (arg == "--generic-gamepad-policy")
        {
            std::string val = getNextArg();
            if (!val.empty())
            {
                std::transform(val.begin(), val.end(), val.begin(), [](unsigned char c) { return std::tolower(c); });
                m_config.genericGamepadPolicy = val;
            }
        }
        else if (arg == "--legacy-gamepad-policy")
        {
            std::string val = getNextArg();
            if (!val.empty())
            {
                std::transform(val.begin(), val.end(), val.begin(), [](unsigned char c) { return std::tolower(c); });
                m_config.legacyGamepadPolicy = val;
            }
        }
        else if (arg == "--dualsense-native")
        {
            std::string val = getNextArg();
            std::transform(val.begin(), val.end(), val.begin(), [](unsigned char c) { return std::tolower(c); });
            m_config.allowDualSenseNative =
                val == "1" || val == "true" || val == "on" || val == "enabled";
        }
        else if (arg == "--dualsense-ds4-compatibility")
        {
            std::string val = getNextArg();
            std::transform(val.begin(), val.end(), val.begin(), [](unsigned char c) { return std::tolower(c); });
            m_config.allowDualSenseDs4Compatibility =
                val == "1" || val == "true" || val == "on" || val == "enabled";
        }
        else if (arg == "--selftest" || arg == "--self-test")
        {
            // Capture self-test for N seconds (no WebRTC client), then exit.
            std::string val = getNextArg();
            m_config.selfTestSeconds = val.empty() ? 60.0 : std::stod(val);
        }
        else if (arg == "--record")
        {
            // Record the encoded bitstream during --selftest to this file path.
            m_config.recordPath = getNextArg();
        }
        else if (arg == "--seat-state-file")
        {
            m_config.seatStateFile = getNextArg();
        }
        else if (arg == "--block-system-keys")
        {
            m_config.blockSystemKeys = true;
        }
        else if (arg == "--transport" || arg == "-t")
        {
            std::string val = getNextArg();
            if (!val.empty())
            {
                std::transform(val.begin(), val.end(), val.begin(), [](unsigned char c) { return std::tolower(c); });
                m_config.transport = val;
            }
        }
        else if (arg == "--stun-url")
        {
            std::string val = getNextArg();
            if (!val.empty()) m_config.stunUrl = val;
        }
        else if (arg == "--turn-url")
        {
            std::string val = getNextArg();
            if (!val.empty()) m_config.turnUrl = val;
        }
        else if (arg == "--turn-user")
        {
            std::string val = getNextArg();
            if (!val.empty()) m_config.turnUsername = val;
        }
        else if (arg == "--turn-credential")
        {
            std::string val = getNextArg();
            if (!val.empty()) m_config.turnCredential = val;
        }
        else if (arg == "--public-ip")
        {
            std::string val = getNextArg();
            if (!val.empty()) m_config.publicIp = val;
        }
        else if (arg == "--public-port")
        {
            std::string val = getNextArg();
            if (!val.empty()) m_config.publicPort = static_cast<uint16_t>(std::stoi(val));
        }
        else if (arg == "--min-media-port")
        {
            std::string val = getNextArg();
            if (!val.empty()) m_config.minMediaPort = static_cast<uint16_t>(std::stoi(val));
        }
        else if (arg == "--max-media-port")
        {
            std::string val = getNextArg();
            if (!val.empty()) m_config.maxMediaPort = static_cast<uint16_t>(std::stoi(val));
        }
        else if (arg == "--signaling-path")
        {
            std::string val = getNextArg();
            if (!val.empty()) m_config.signalingPath = val;
        }
        else if (arg == "--ice-transport-policy")
        {
            // "all" = gather host + srflx + relay candidates (default)
            // "relay" = force TURN relay only (NVIDIA Omniverse pattern for cloud NAT)
            std::string val = getNextArg();
            if (!val.empty())
            {
                std::transform(val.begin(), val.end(), val.begin(), [](unsigned char c) { return std::tolower(c); });
                m_config.iceTransportPolicy = val;
            }
        }
        else if (arg == "--session-id")
        {
            std::string val = getNextArg();
            if (!val.empty()) m_config.sessionId = val;
        }
        else if (arg == "--signaling-url")
        {
            std::string val = getNextArg();
            if (!val.empty()) m_config.signalingUrl = val;
        }
        else if (arg == "--region")
        {
            std::string val = getNextArg();
            if (!val.empty()) m_config.region = val;
        }
    }

    // Secrets and identity come from the environment, never the command line:
    // argv is world-readable via /proc and shows up in process listings and
    // crash reports, so a token passed as a flag leaks to anyone on the box.
    auto fromEnv = [](const char* name) -> std::string {
        const char* v = std::getenv(name);
        return (v && *v) ? std::string(v) : std::string();
    };

    if (m_config.sessionId.empty())    m_config.sessionId    = fromEnv("SESSION_ID");
    if (m_config.signalingUrl.empty()) m_config.signalingUrl = fromEnv("SIGNALING_URL");
    if (m_config.region.empty())       m_config.region       = fromEnv("REGION");
    if (m_config.workerToken.empty())  m_config.workerToken  = fromEnv("WORKER_TOKEN");
    if (m_config.ticketSecret.empty()) m_config.ticketSecret = fromEnv("STREAM_TICKET_SECRET");
    if (m_config.controlToken.empty())  m_config.controlToken = fromEnv("STREAM_CONTROL_TOKEN");
    if (m_config.vmId.empty())         m_config.vmId         = fromEnv("NIMBUS_VM_ID");
    if (m_config.hostId.empty())       m_config.hostId       = fromEnv("NIMBUS_HOST_ID");
    if (const std::string wait = fromEnv("GAME_START_TIMEOUT_S"); !wait.empty())
        m_config.gameStartTimeoutS = std::clamp(std::atoi(wait.c_str()), 0, 3600);

    m_port = m_config.port;
}

// AMD pattern: Init creates AVStreamer + ControllerManager early, then runs init sequence
ServerApp::EStatus ServerApp::Init(int argc, const char** argv)
{
    EStatus result = EStatus::FAIL;

    ParseCommandLine(argc, argv);

    std::cerr << "[NimbusStreamServer] Initializing on port " << m_port
              << " (transport: " << m_config.transport << ")...\n";

    // AMD pattern: create AVStreamer and ControllerManager before init sequence
    m_avStreamer = std::make_shared<AVStreamer>();
    m_controllerManager = std::make_shared<ctls::svr::ControllerManager>();
    m_sessionManager = std::make_unique<SessionManager>();

    if (!OnAppInit())
    {
        std::cerr << "[NimbusStreamServer] Failed to initialize application\n";
    }
    else if (!InitVideoCapture())
    {
        std::cerr << "[NimbusStreamServer] Failed to initialize video capture (NvFBC)\n";
    }
    else if (!InitVideoCodec())
    {
        std::cerr << "[NimbusStreamServer] Failed to initialize video encoder (NVENC)\n";
    }
    else
    {
        // AMD pattern: audio capture failure is non-fatal — continue even if it fails
        if (!InitAudioCapture())
        {
            std::cerr << "[NimbusStreamServer] Warning: audio capture unavailable\n";
        }

        // AMD pattern: audio codec failure is non-fatal — continue even if it fails
        if (!InitAudioCodec())
        {
            std::cerr << "[NimbusStreamServer] Warning: audio codec init failed\n";
        }

        if (!InitNetwork())
        {
            std::cerr << "[NimbusStreamServer] Failed to initialize network transport\n";
        }
        else if (!InitStreamer())
        {
            std::cerr << "[NimbusStreamServer] Failed to initialize A/V Streamer\n";
        }
        else if (!InitControllers())
        {
            std::cerr << "[NimbusStreamServer] Failed to initialize controllers\n";
        }
        else
        {
            m_initialized = true;
            result = EStatus::OK;
            std::cerr << "[NimbusStreamServer] Initialization complete — "
                      << m_config.videoCodec << " @ " << m_config.fps << "fps, "
                      << m_config.resolutionW << "x" << m_config.resolutionH << ", "
                      << (m_config.videoBitrate / 1000000) << " Mbps\n";
        }
    }

    return result;
}

// AMD pattern: Terminate in reverse init order
void ServerApp::Terminate()
{
    std::cerr << "[NimbusStreamServer] Shutting down...\n";

    // The capture thread feeds the streamer and codec, so stop it first.
    TerminateAudioCapture();
    TerminateStreamer();
    TerminateAudioCodec();
    TerminateVideoCodec();
    TerminateVideoCapture();
    TerminateNetwork();
    TerminateControllers();
    OnAppTerminate();

    m_avStreamer.reset();
    m_sessionManager.reset();
    m_initialized = false;
    std::cerr << "[NimbusStreamServer] Shutdown complete\n";
}

bool ServerApp::RunServer()
{
    std::cerr << "[NimbusStreamServer] Server running on port " << m_port << "\n";
    while (!g_shutdownRequested.load())
    {
        PollSeatState();
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    return true;
}

void ServerApp::ShutdownRunningServer()
{
    g_shutdownRequested.store(true);
}

void ServerApp::PollSeatState()
{
    using util::seat::SeatState;

    // Without a session id a seat file left by an earlier session would match.
    if (m_config.seatStateFile.empty() || m_config.sessionId.empty())
        return;

    const auto now = std::chrono::steady_clock::now();
    if (now - m_lastSeatPoll >= std::chrono::seconds(1))
    {
        m_lastSeatPoll = now;

        std::string content;
        {
            std::ifstream in(m_config.seatStateFile, std::ios::binary);
            if (in)
            {
                content.resize(util::seat::SEAT_STATE_FILE_MAX_BYTES + 1);
                in.read(&content[0], static_cast<std::streamsize>(content.size()));
                content.resize(static_cast<size_t>(in.gcount()));
            }
        }

        const SeatState state = util::seat::ParseSeatStateFile(content, m_config.sessionId);
        // A seat never reopens once its title has exited.
        if (state != SeatState::UNKNOWN && state != m_seatState &&
            m_seatState != SeatState::TITLE_EXITED)
        {
            m_seatState = state;
            if (state == SeatState::TITLE_EXITED)
                m_seatExitedAt = now;
            std::cerr << "[NimbusStreamServer] Game seat state: "
                      << util::seat::SeatStateName(state) << "\n";

            if (auto webrtc = std::dynamic_pointer_cast<transport_webrtc::WebRTCServerTransportImpl>(m_transport))
            {
                const auto message = util::seat::BuildSeatStateMessage(state);
                webrtc->BroadcastControlMessage(message.data(), message.size());
            }
        }
    }

    // Give the client a moment to receive the exit notice before the stream
    // closes. The client's disconnect report then lets the control plane end
    // the session.
    if (m_seatState == SeatState::TITLE_EXITED && !m_seatClosed.load() &&
        now - m_seatExitedAt >= std::chrono::seconds(3))
    {
        m_seatClosed.store(true);
        std::cerr << "[NimbusStreamServer] Game seat closed: the title exited. "
                     "Disconnecting the client and refusing reconnects.\n";
        if (m_transport)
            m_transport->DisconnectAllSessions();
    }
}

// Capture self-test: drive the REAL capture->NVENC path for N seconds with no
// WebRTC client. Proves the NvFBC(DXGI Desktop Duplication on the NVIDIA vGPU
// display) -> NVENC pipeline produces real frames end to end.
bool ServerApp::RunCaptureSelfTest()
{
    if (!m_avStreamer || !m_avStreamerInitialized)
    {
        std::cerr << "[SelfTest] FAIL: AVStreamer not initialized\n";
        return false;
    }

    const double secs = m_config.selfTestSeconds;
    std::cerr << "\n[SelfTest] ===== Capture E2E self-test: " << secs
              << "s on the NVIDIA vGPU display (no WebRTC client) =====\n";

    AVStreamer::SelfTestResult r = m_avStreamer->RunCaptureSelfTest(secs, m_config.recordPath);

    std::cerr << "[SelfTest] result:\n"
              << "[SelfTest]   ok                 = " << (r.ok ? "YES" : "NO") << "\n"
              << "[SelfTest]   resolution         = " << r.width << "x" << r.height << "\n"
              << "[SelfTest]   duration           = " << r.seconds << " s\n"
              << "[SelfTest]   frames captured    = " << r.framesCaptured << "\n"
              << "[SelfTest]   frames encoded     = " << r.framesEncoded << "\n"
              << "[SelfTest]   capture FPS        = " << r.captureFps << "\n"
              << "[SelfTest]   encode  FPS        = " << r.encodeFps << "\n"
              << "[SelfTest]   session recreations= " << r.sessionRecreations << "\n";
    if (!r.recordPath.empty())
        std::cerr << "[SelfTest]   recording written  = " << r.recordPath << "\n";
    if (!r.note.empty())
        std::cerr << "[SelfTest]   note               = " << r.note << "\n";

    std::cerr << "[SelfTest] ===== " << (r.ok ? "PASS" : "FAIL")
              << " =====\n";
    return r.ok;
}

bool ServerApp::OnAppInit()
{
    m_maxConcurrentConnections = m_config.maxClients;
    return true;
}

void ServerApp::OnAppTerminate() {}

bool ServerApp::InitVideoCapture()
{
    m_videoStreamDescriptor.SetFramerate(static_cast<float>(m_config.fps));
    m_videoStreamDescriptor.SetResolution(NConstructSize(m_config.resolutionW, m_config.resolutionH));
    return true;
}

void ServerApp::TerminateVideoCapture() {}

bool ServerApp::InitAudioCapture()
{
    m_audioStreamDescriptor.SetSamplingRate(m_config.audioSampleRate);
    m_audioStreamDescriptor.SetNumOfChannels(m_config.audioChannels);
    return true;
}

void ServerApp::TerminateAudioCapture() {}

bool ServerApp::InitVideoCodec()
{
    std::string codecUpper = m_config.videoCodec;
    std::transform(codecUpper.begin(), codecUpper.end(), codecUpper.begin(),
        [](unsigned char c) { return std::toupper(c); });
    if (codecUpper != "H264" && codecUpper != "HEVC" && codecUpper != "AV1")
    {
        std::cerr << "[NimbusStreamServer] Unsupported video codec: " << m_config.videoCodec << "\n";
        return false;
    }

    // NVENC per-codec encode ceilings (NVENC Application Note v13.0, Ada AD102):
    // H.264 tops out at 4096x4096; HEVC and AV1 reach 8192x8192. 4K (3840x2160)
    // is valid on all three, so the boundary sits above 4096 wide, not at 4K.
    // Rejecting here keeps the encoder from quietly becoming a codec the client
    // never negotiated in its SDP.
    const int32_t codecMax = (codecUpper == "H264") ? 4096 : 8192;
    if (m_config.resolutionW > codecMax || m_config.resolutionH > codecMax)
    {
        std::cerr << "[NimbusStreamServer] " << codecUpper << " NVENC maximum is "
                  << codecMax << "x" << codecMax << ", but "
                  << m_config.resolutionW << "x" << m_config.resolutionH << " was requested.\n"
                  << "[NimbusStreamServer]   Use --resolution up to " << codecMax << "x" << codecMax
                  << ", or --codec hevc / --codec av1 (8192x8192).\n"
                  << "[NimbusStreamServer]   Supported ceiling on this platform is 4K60 "
                     "(3840x2160 @ 60 fps) on HEVC.\n";
        return false;
    }

    return true;
}

void ServerApp::TerminateVideoCodec()
{
    m_videoEncoder.reset();
}

bool ServerApp::InitAudioCodec()
{
    return true;
}

void ServerApp::TerminateAudioCodec()
{
    m_audioEncoder.reset();
}

// AMD pattern: InitNetwork creates transport, registers callbacks
// ConnectionManagerCallback → this (ServerApp)
// VideoSenderCallback, VideoStatsCallback → m_avStreamer
// AudioSenderCallback → m_avStreamer
// InputControllerCallback → m_controllerManager
//
// Extended: --transport webrtc creates WebRTCServerTransportImpl with
// ICE/TURN configuration and signaling WebSocket server.
bool ServerApp::InitNetwork()
{
    if (m_config.transport == "webrtc")
    {
        // ── WebRTC transport path ────────────────────────────────────────
        auto webrtcTransport = std::make_shared<transport_webrtc::WebRTCServerTransportImpl>();
        transport_webrtc::WebRTCServerInitParams initParams;

        initParams.SetSignalingPort(m_port);
        initParams.SetSignalingPath(m_config.signalingPath);
        initParams.SetWidth(m_config.resolutionW);
        initParams.SetHeight(m_config.resolutionH);
        initParams.SetTargetFPS(static_cast<float>(m_config.fps));
        initParams.SetTargetBitrate(static_cast<uint32_t>(m_config.videoBitrate));
        initParams.SetVideoCodec(m_config.videoCodec);
        initParams.SetAudioCodec(m_config.audioCodec);
        initParams.SetMaxSessions(static_cast<uint32_t>(m_config.maxClients));
        initParams.SetMinMediaPort(m_config.minMediaPort);
        initParams.SetMaxMediaPort(m_config.maxMediaPort);

        // Session identity + signaling authorization.
        initParams.SetSessionId(m_config.sessionId);
        initParams.SetTicketSecret(m_config.ticketSecret);
        initParams.SetControlToken(m_config.controlToken);
        initParams.SetGatewayUrl(m_config.signalingUrl);
        initParams.SetWorkerToken(m_config.workerToken);
        initParams.SetRegion(m_config.region);
        initParams.SetVmId(m_config.vmId);
        initParams.SetHostId(m_config.hostId);

        if (initParams.UseCentralizedSignaling())
        {
            std::cerr << "[NimbusStreamServer] Signaling: gateway mode (outbound to "
                      << m_config.signalingUrl << ")\n";
        }
        else
        {
            std::cerr << "[NimbusStreamServer] Signaling: direct mode on port " << m_port
                      << (m_config.ticketSecret.empty() ? " (UNAUTHENTICATED - development only)"
                                                        : " (ticket auth enabled)")
                      << "\n";
        }

        if (!m_config.publicIp.empty())
        {
            initParams.SetPublicIp(m_config.publicIp);
        }
        if (m_config.publicPort != 0)
        {
            initParams.SetPublicPort(m_config.publicPort);
        }

        // ICE transport policy — controls which candidate types libwebrtc gathers.
        // "relay" forces all media through TURN (NVIDIA Omniverse cloud pattern).
        // "all" allows direct connections when possible (lower latency).
        initParams.SetIceTransportPolicyFromString(m_config.iceTransportPolicy);
        std::cerr << "[NimbusStreamServer] ICE transport policy: " << m_config.iceTransportPolicy << "\n";

        // ICE server configuration — this is the critical piece for NAT traversal.
        // Without TURN servers, libwebrtc only generates host candidates with
        // private IPs that remote browsers can never reach.

        // Add STUN server (for srflx candidates)
        if (!m_config.stunUrl.empty())
        {
            initParams.AddIceServer(m_config.stunUrl);
            std::cerr << "[NimbusStreamServer] ICE: STUN server: " << m_config.stunUrl << "\n";
        }

        // Add TURN server (for relay candidates — required when STUN fails)
        if (!m_config.turnUrl.empty())
        {
            initParams.AddIceServer(m_config.turnUrl, m_config.turnUsername, m_config.turnCredential);
            std::cerr << "[NimbusStreamServer] ICE: TURN server: " << m_config.turnUrl
                      << " user=" << m_config.turnUsername << "\n";
        }

        // If no ICE servers specified at all, add Google's public STUN as fallback.
        // This won't help behind symmetric NAT but is better than nothing.
        if (m_config.stunUrl.empty() && m_config.turnUrl.empty())
        {
            initParams.AddIceServer("stun:stun.l.google.com:19302");
            std::cerr << "[NimbusStreamServer] ICE: no STUN/TURN configured, using Google STUN fallback\n";
        }

        initParams.AddVideoStream(m_videoStreamDescriptor);
        initParams.AddAudioStream(m_audioStreamDescriptor);

        // AMD pattern: register callbacks to different objects
        initParams.SetCallback(static_cast<ServerTransport::ConnectionManagerCallback*>(this));
        initParams.SetCallback(static_cast<ServerTransport::VideoSenderCallback*>(m_avStreamer.get()));
        initParams.SetCallback(static_cast<ServerTransport::VideoStatsCallback*>(m_avStreamer.get()));
        initParams.SetCallback(static_cast<ServerTransport::AudioSenderCallback*>(m_avStreamer.get()));
        initParams.SetCallback(static_cast<ServerTransport::InputControllerCallback*>(m_controllerManager.get()));

        auto result = webrtcTransport->Start(initParams);
        if (result != Result::OK)
        {
            std::cerr << "[NimbusStreamServer] Failed to start WebRTC transport on port " << m_port << "\n";
            return false;
        }

        m_transport = webrtcTransport;

        // NOTE: WebRTCServerTransportImpl::Start() already creates and starts
        // a SignalingHandler internally. We do NOT create a second one here —
        // that would cause a port conflict (EADDRINUSE) since both would try
        // to bind to the same signaling port.
        //
        // The internal SignalingHandler is accessible via the transport's
        // m_signalingHandler member. ICE server configuration is passed via
        // WebRTCServerInitParams and the transport forwards it to the
        // SignalingHandler's join-ack messages automatically.

        std::cerr << "[NimbusStreamServer] WebRTC transport started on port " << m_port
                  << " (signaling: " << m_config.signalingPath << ")\n";
        return true;
    }
    else
    {
#ifndef _WIN32
        // ── Nimbus raw UDP/TCP transport path (original) ─────────────────
        // transport-nimbus is the Linux-only custom UDP/TCP transport (POSIX
        // sockets). It is excluded from the Windows SDK build, so this path is
        // compiled only on non-Windows. On Windows the server is WebRTC-only.
        m_transport = std::make_shared<transport_nimbus::ServerTransportImpl>();
        transport_nimbus::ServerTransportImpl::ServerInitParametersNimbus initParams;

        initParams.SetPort(m_port);
        initParams.SetNetworkType(ServerTransport::NETWORK_TYPE::NETWORK_UDP);

        if (m_config.encrypted && !m_config.passphrase.empty())
        {
            initParams.SetPassphrase(m_config.passphrase);
        }

        initParams.AddVideoStream(m_videoStreamDescriptor);
        initParams.AddAudioStream(m_audioStreamDescriptor);

        // AMD pattern: register callbacks to different objects
        initParams.SetCallback(static_cast<ServerTransport::ConnectionManagerCallback*>(this));
        initParams.SetCallback(static_cast<ServerTransport::VideoSenderCallback*>(m_avStreamer.get()));
        initParams.SetCallback(static_cast<ServerTransport::VideoStatsCallback*>(m_avStreamer.get()));
        initParams.SetCallback(static_cast<ServerTransport::AudioSenderCallback*>(m_avStreamer.get()));
        initParams.SetCallback(static_cast<ServerTransport::InputControllerCallback*>(m_controllerManager.get()));

        auto result = m_transport->Start(initParams);
        if (result != Result::OK)
        {
            std::cerr << "[NimbusStreamServer] Failed to start transport on port " << m_port << "\n";
            m_transport.reset();
            return false;
        }

        std::cerr << "[NimbusStreamServer] Transport started on port " << m_port << "\n";
        return true;
#else
        // Windows: only the WebRTC (GStreamer webrtcbin) transport is built.
        // The raw UDP/TCP transport-nimbus path is Linux-only.
        std::cerr << "[NimbusStreamServer] transport '" << m_config.transport
                  << "' is not supported on Windows (WebRTC-only build). "
                  << "Set transport=webrtc.\n";
        return false;
#endif
    }
}

void ServerApp::TerminateNetwork()
{
    if (m_signalingHandler)
    {
        m_signalingHandler->Stop();
        m_signalingHandler.reset();
    }
    if (m_transport)
    {
        m_transport->Shutdown();
        m_transport.reset();
    }
}

// AMD pattern: InitStreamer creates adapters, output pipelines, QoS, then inits AVStreamer
bool ServerApp::InitStreamer()
{
    // Subclass (ServerAppLinux) overrides this to create the full pipeline
    return true;
}

void ServerApp::TerminateStreamer()
{
    m_avStreamerInitialized = false;
    if (m_avStreamer)
    {
        m_avStreamer->Terminate();
    }
    if (m_videoOutput)
    {
        m_videoOutput->Terminate();
        m_videoOutput.reset();
    }
    m_videoTransmitterAdapter.reset();
    m_audioOutput.reset();
    m_audioTransmitterAdapter.reset();
}

bool ServerApp::InitControllers()
{
    if (!m_controllerManager) return false;
    m_controllerManager->SetServerTransport(m_transport);
    return true;
}

void ServerApp::TerminateControllers()
{
    if (m_controllerManager)
    {
        m_controllerManager->TerminateControllers();
        m_controllerManager.reset();
    }
}

// ── ConnectionManagerCallback ONLY (AMD 1:1) ────────────────────────────────

ServerTransport::ConnectionManagerCallback::ClientAction
ServerApp::OnDiscoveryRequest(const char* clientID)
{
    std::lock_guard<std::recursive_mutex> lock(m_guard);
    if (m_avStreamerInitialized && m_activeSessions.size() < m_maxConcurrentConnections)
    {
        std::cerr << "[NimbusStreamServer] Discovery accepted from " << (clientID ? clientID : "unknown") << "\n";
        return ClientAction::ACCEPT;
    }
    std::cerr << "[NimbusStreamServer] Discovery refused (max connections or not initialized)\n";
    return ClientAction::REFUSE;
}

ServerTransport::ConnectionManagerCallback::ClientAction
ServerApp::OnConnectionRequest(SessionHandle session, const char* clientID, ClientRole role)
{
    std::lock_guard<std::recursive_mutex> lock(m_guard);
    if (m_seatClosed.load())
    {
        std::cerr << "[NimbusStreamServer] Connection refused: game seat closed after the title exited\n";
        return ClientAction::REFUSE;
    }
    if (!m_avStreamerInitialized)
    {
        std::cerr << "[NimbusStreamServer] Connection refused: streamer not initialized\n";
        return ClientAction::REFUSE;
    }

    SessionClientBinding binding(session, clientID ? clientID : "");
    if (m_activeSessions.find(binding) == m_activeSessions.end())
    {
        if (m_activeSessions.size() < m_maxConcurrentConnections)
        {
            m_activeSessions.insert(binding);
            std::cerr << "[NimbusStreamServer] Connection accepted: session=" << session
                      << " client=" << (clientID ? clientID : "unknown")
                      << " role=" << (role == ClientRole::CONTROLLER ? "controller" : "viewer") << "\n";
            return ClientAction::ACCEPT;
        }
        std::cerr << "[NimbusStreamServer] Connection refused: max connections reached\n";
        return ClientAction::REFUSE;
    }

    // Already connected — accept reconnection (AMD pattern)
    return ClientAction::ACCEPT;
}

void ServerApp::OnClientSubscribed(SessionHandle session)
{
    std::lock_guard<std::recursive_mutex> lock(m_guard);
    if (!m_activeSessions.empty() && m_controllerManager && !m_controllerManager->Started())
    {
        m_controllerManager->Start();
        std::cerr << "[NimbusStreamServer] Controller manager started\n";
    }

    // AMD pattern: OnClientSubscribed → session is now active and streaming
    // Transition SessionManager from LAUNCHING → STREAMING
    if (m_sessionManager)
    {
        m_sessionManager->OnStreamingStarted();
    }
}

void ServerApp::OnClientDisconnected(SessionHandle session, DisconnectReason reason)
{
    ctls::svr::ControllerManager::Ptr controllerManager;
    bool lastClient = false;
    {
        std::lock_guard<std::recursive_mutex> lock(m_guard);
        controllerManager = m_controllerManager;

        // Find and remove session (AMD pattern: iterate to find by handle)
        for (auto it = m_activeSessions.begin(); it != m_activeSessions.end(); ++it)
        {
            if (it->session == session)
            {
                m_activeSessions.erase(it);
                break;
            }
        }
        lastClient = m_activeSessions.empty();

        if (m_avStreamerInitialized && m_avStreamer)
        {
            m_avStreamer->OnSessionDisconnected(session);
        }

        const char* reasonStr = "unknown";
        switch (reason)
        {
        case DisconnectReason::CLIENT_DISCONNECTED: reasonStr = "disconnected"; break;
        case DisconnectReason::TIMEOUT:             reasonStr = "timeout"; break;
        case DisconnectReason::ICE_FAILURE:         reasonStr = "ice_failure"; break;
        case DisconnectReason::DTLS_FAILURE:        reasonStr = "dtls_failure"; break;
        }
        std::cerr << "[NimbusStreamServer] Client disconnected: session=" << session
                  << " reason=" << reasonStr << " remaining=" << m_activeSessions.size() << "\n";
    }

    // AMD pattern: stop controllers when no clients remain
    if (lastClient && controllerManager && controllerManager->Started())
    {
        controllerManager->Stop();
        std::cerr << "[NimbusStreamServer] Controller manager stopped\n";
    }

    // AMD pattern: OnClientDisconnected with 0 remaining → stop game session
    // Maps to AMD's cleanup in OnClientDisconnected (line 1084-1110)
    if (lastClient && m_sessionManager)
    {
        m_sessionManager->OnStreamingStopped();
    }
}

} // namespace nsdk

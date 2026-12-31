/*
 * NimbusStreamServer — Production libwebrtc Streaming Server Entry Point
 *
 * This is the production binary deployed to GPU VMs. It uses the full
 * ServerAppLinux pipeline (AMD RemoteDesktopServer pattern):
 *
 *   NvFBC (CUDA) → CUdeviceptr → NVENC (via VideoEncodeEngine) → WebRTC RTP → browser
 *   PulseAudio → PCM → WebRTC Opus encoder → RTP → browser
 *   Browser → DataChannel → XTest/uinput input injection
 *
 * Architecture (AMD SDK RemoteDesktopServer 1:1):
 *   ServerAppLinux::Init() runs the full initialization chain:
 *     OnAppInit     → X11 display + CUDA context
 *     InitVideoCapture → NvFBC CUDA capture session
 *     InitVideoCodec   → NVENC H.264/HEVC/AV1 encoder
 *     InitAudioCapture → PulseAudio loopback capture
 *     InitAudioCodec   → Opus encoder
 *     InitNetwork      → WebRTCServerTransportImpl + SignalingHandler
 *     InitStreamer      → Wire AVStreamer (capture thread + callbacks)
 *     InitControllers   → uinput mouse/keyboard/gamepad injectors
 *
 *   When a browser connects via WebSocket → SDP → ICE:
 *     OnSessionConnected → auto-subscribe video+audio
 *     AVStreamer::OnVideoStreamSubscribed → start capture thread
 *     VideoCaptureThreadFunc → NvFBCCapture::GrabFrame() loop
 *     CaptureVideo → cuMemcpyDtoD → MonoscopicVideoOutput::SubmitCapturedFrame
 *     MonoscopicVideoOutput → NVENC encode → VideoTransmitterAdapter
 *     VideoTransmitterAdapter → SendVideoFrame → rtc::Track::send()
 *     libdatachannel H264RtpPacketizer → RTP → DTLS-SRTP → network
 *
 * Usage:
 *   ./nimbus-stream-server \
 *     --port 8443 --transport webrtc \
 *     --resolution 1920x1080 --fps 60 \
 *     --bitrate 10000000 --codec h264 \
 *     --public-ip 203.0.113.20 \
 *     --stun-url stun:stun.l.google.com:19302
 *
 * VM requirements:
 *   - NVIDIA GPU with NVENC + NvFBC (datacenter/vGPU, driver 570+)
 *   - libnvidia-fbc.so.1, libnvidia-encode.so.1, libcuda.so.1
 *   - X11 display running (DISPLAY=:0 or :1)
 *   - PulseAudio for audio capture
 *   - libXtst for XTest keyboard/mouse injection
 *   - /dev/uinput for virtual gamepad
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

// Platform app selection (AMD pattern: main.cpp picks the platform subclass).
//   Windows → ServerAppWin (DXGI + CUDA + NvFBC + NVENC + WASAPI + SendInput/ViGEm)
//   Linux   → ServerAppLinux (X11/DIRECT + CUDA + NvFBC + NVENC + ALSA + uinput)
#ifdef _WIN32
#include "ServerAppWin.h"
namespace nsdk { using ServerAppPlatform = ServerAppWin; }
#else
#include "ServerAppLinux.h"
namespace nsdk { using ServerAppPlatform = ServerAppLinux; }
#endif

#include <iostream>
#include <string>
#include <cstdlib>
#include <cstring>
#include <vector>
#ifndef _WIN32
#include <unistd.h>
#endif

#include "sdk/util/telemetry/Telemetry.h"

// =============================================================================
// Main
//
// AMD pattern (RemoteDesktopServer/main.cpp):
//   1. Create platform-specific ServerApp subclass
//   2. Call Init(argc, argv) — runs full pipeline initialization
//   3. Call RunServer() — blocks until SIGTERM/SIGINT
//   4. Call Terminate() — cleanup in reverse init order
//
// The entire capture pipeline (NvFBC → NVENC → WebRTC) is managed by
// ServerAppLinux. No manual transport or capture setup needed here.
// =============================================================================

static void PrintUsage(const char* argv0)
{
    std::cerr
        << "Usage: " << argv0 << " [options]\n"
        << "\n"
        << "Options:\n"
        << "  --port N               Signaling port (default: 8443)\n"
        << "  --transport TYPE       Transport: webrtc|nimbus (default: webrtc)\n"
        << "  --resolution WxH       Capture/encode resolution (default: 1920x1080)\n"
        << "  --fps N                Target FPS (default: 60)\n"
        << "  --max-fps N            Highest FPS a player may switch to mid-session (default: 240)\n"
        << "  --bitrate N            Target bitrate in bps (default: 10000000)\n"
        << "  --codec CODEC          Video codec: h264|hevc|av1 (default: h264)\n"
        << "  --stun-url URI         STUN server URI\n"
        << "  --turn-url URI         TURN server URI\n"
        << "  --turn-user USER       TURN username\n"
        << "  --turn-credential PASS TURN credential\n"
        << "  --ice-transport-policy P  ICE policy: all|relay (default: all)\n"
        << "  --display DISP         X11 display (default: from $DISPLAY)\n"
        << "  --signaling-path PATH  WebSocket path (default: /ws)\n"
        << "  --signaling-url URL    Regional WSS gateway (token comes from WORKER_TOKEN env)\n"
        << "  --session-id ID        Session identity (default: SESSION_ID env)\n"
        << "  --region NAME          Worker region (default: REGION env)\n"
        << "  --public-ip IP         Public IP for ICE candidates\n"
        << "  --min-media-port N     Min media port (default: 47998)\n"
        << "  --max-media-port N     Max media port (default: 48020)\n"
        << "  --max-clients N        Max concurrent clients (default: 1)\n"
        << "  --gamepad-type TYPE    Attachment target policy: auto|xbox|ds4|dualsense\n"
        << "  --playstation-as MODE  What games see for a PlayStation controller: xbox|native (default: xbox)\n"
        << "  --generic-gamepad-policy MODE  Standard generic controller policy: reject|x360\n"
        << "  --legacy-gamepad-policy MODE   Legacy GAMEPAD_CONNECT policy: reject|x360\n"
        << "  --dualsense-native MODE        Prefer virtual DualSense HID for PS5: on|off\n"
        << "  --dualsense-ds4-compatibility MODE  Permit PS5->virtual DS4 fallback: on|off\n"
        << "  --target-pid PID       Gamescope PID for NvFBC DIRECT capture (no X11)\n"
        << "  --selftest N           Run capture->NVENC self-test for N seconds, print result, exit\n"
        << "  --record FILE          During --selftest, record the encoded H.264/H.265 stream to FILE\n"
        << "  --seat-state-file FILE Game seat state file; the seat closes when the title exits\n"
        << "  --block-system-keys    Drop the Windows keys from client keyboard input\n"
        << "  --help                 Show this help\n"
        << "\n"
        << "Example:\n"
        << "  " << argv0 << " --port 8443 --transport webrtc --fps 60 --bitrate 15000000\n"
        << std::endl;
}

int main(int argc, char* argv[])
{
    std::cerr << "=== NimbusStreamServer — libwebrtc Native Streaming Server ===\n";
    std::cerr << "NvFBC CUDA capture + NVENC + libwebrtc + XTest/uinput input\n\n";

    // ── Telemetry (Sentry) — initialize first so early errors/crashes report ──
    // DSN: SENTRY_DSN env overrides; otherwise the nimbus-stream-cpp project DSN.
    // sentry-native installs a crash handler that uploads a minidump + stack on
    // native faults (e.g. the nvcuda64.dll access-violation on reconnect).
    {
        const char* dsnEnv = std::getenv("SENTRY_DSN");
        std::string dsn = dsnEnv && *dsnEnv ? dsnEnv
            : "https://00576bf169425af302cda79fe30e4f4f@o4511522330640384.ingest.us.sentry.io/4511522335031296";
        const char* envName = std::getenv("NIMBUS_ENV");
        if (nsdk::util::Telemetry::Init(dsn, envName ? envName : "production",
                                        "nimbus-stream-cpp@2.0.0"))
        {
            nsdk::util::Telemetry::CaptureMessage(
                nsdk::util::Telemetry::Level::Info, "boot",
                "NimbusStreamServer telemetry initialized");
            std::cerr << "[NimbusStreamServer] Sentry telemetry active\n";
        }
    }

    // ── Pre-process CLI: handle --display and --help before ServerApp ─────
    //
    // ServerApp::ParseCommandLine handles most args, but --display is not
    // part of the ServerConfig (it's an environment variable). We extract
    // it here and set DISPLAY before Init() opens X11.
    //
    // We also translate legacy arg names from the old main.cpp:
    //   --signaling-port → --port
    //   --turn-pass      → --turn-credential
    //   --width/--height → --resolution WxH

    std::string display;
    bool showHelp = false;

    // Build a new argv that ServerApp::ParseCommandLine understands.
    // We translate the old-style args and inject --transport webrtc as default.
    std::vector<std::string> newArgs;
    newArgs.push_back(argv[0]);

    bool hasTransport = false;
    bool hasPort = false;
    int width = 0, height = 0;

    for (int i = 1; i < argc; i++)
    {
        std::string arg = argv[i];

        if (arg == "--help" || arg == "-h")
        {
            showHelp = true;
            continue;
        }

        // Extract --display (not a ServerConfig field — it's env var)
        if (arg == "--display" && i + 1 < argc)
        {
            display = argv[++i];
            continue;
        }

        // Translate --signaling-port → --port
        if (arg == "--signaling-port" && i + 1 < argc)
        {
            newArgs.push_back("--port");
            newArgs.push_back(argv[++i]);
            hasPort = true;
            continue;
        }

        // Translate --turn-pass → --turn-credential
        if (arg == "--turn-pass" && i + 1 < argc)
        {
            newArgs.push_back("--turn-credential");
            newArgs.push_back(argv[++i]);
            continue;
        }

        // Translate --stun → --stun-url
        if (arg == "--stun" && i + 1 < argc)
        {
            newArgs.push_back("--stun-url");
            newArgs.push_back(argv[++i]);
            continue;
        }

        // Translate --width/--height to deferred --resolution
        if (arg == "--width" && i + 1 < argc)
        {
            width = std::atoi(argv[++i]);
            continue;
        }
        if (arg == "--height" && i + 1 < argc)
        {
            height = std::atoi(argv[++i]);
            continue;
        }

        // Translate --ice-policy → --ice-transport-policy
        if (arg == "--ice-policy" && i + 1 < argc)
        {
            newArgs.push_back("--ice-transport-policy");
            newArgs.push_back(argv[++i]);
            continue;
        }

        // Pass --target-pid through (NvFBC DIRECT mode)
        if (arg == "--target-pid" && i + 1 < argc)
        {
            newArgs.push_back("--target-pid");
            newArgs.push_back(argv[++i]);
            continue;
        }

        // Track if --transport was explicitly set
        if (arg == "--transport" || arg == "-t")
        {
            hasTransport = true;
        }
        if (arg == "--port" || arg == "-p")
        {
            hasPort = true;
        }

        // Pass through all other args (--port, --codec, --bitrate, --fps,
        // --resolution, --turn-url, --turn-user, --turn-credential,
        // --stun-url, --ice-transport-policy, --public-ip, etc.)
        newArgs.push_back(arg);

        // If this arg takes a value, pass the value too
        if ((arg == "--port" || arg == "-p" ||
             arg == "--codec" || arg == "-c" ||
             arg == "--bitrate" || arg == "-b" ||
             arg == "--fps" || arg == "-f" || arg == "--max-fps" ||
             arg == "--resolution" || arg == "-r" ||
             arg == "--transport" || arg == "-t" ||
             arg == "--turn-url" || arg == "--turn-user" || arg == "--turn-credential" ||
             arg == "--stun-url" || arg == "--ice-transport-policy" ||
             arg == "--public-ip" || arg == "--public-port" || arg == "--signaling-path" ||
             arg == "--min-media-port" || arg == "--max-media-port" ||
             arg == "--max-clients" || arg == "--passphrase" ||
             arg == "--audio-codec" || arg == "--target-pid" ||
             arg == "--gamepad-type" || arg == "--gamepad" || arg == "--playstation-as" ||
             arg == "--generic-gamepad-policy" || arg == "--legacy-gamepad-policy" ||
             arg == "--dualsense-native" ||
             arg == "--dualsense-ds4-compatibility" ||
             arg == "--selftest" || arg == "--self-test" ||
             arg == "--record" || arg == "--seat-state-file") && i + 1 < argc)
        {
            newArgs.push_back(argv[++i]);
        }
    }

    if (showHelp)
    {
        PrintUsage(argv[0]);
        return 0;
    }

    // Inject --transport webrtc if not explicitly set (old main.cpp defaulted to webrtc)
    if (!hasTransport)
    {
        newArgs.push_back("--transport");
        newArgs.push_back("webrtc");
    }

    // Inject --port 8443 if not explicitly set (old main.cpp default)
    if (!hasPort)
    {
        newArgs.push_back("--port");
        newArgs.push_back("8443");
    }

    // ── NVCF NodePort model: bridge SM-allocated media endpoint from env ─────
    // The Session Manager allocates nodeIP:nodePort per session and the host/pod
    // delivers it to the worker as environment variables (the K8s-native path,
    // vs. shell-substituting CLI flags). We map those env values to the CLI flags
    // ServerApp already parses, so webrtcbin advertises the correct public ICE
    // host candidate (see WebRTCServerSessionImpl::RewriteHostCandidate). CLI
    // flags, when present, always win (env is fallback only).
    //   NIMBUS_PUBLIC_IP   -> --public-ip   (node public IP; host-candidate IP rewrite)
    //   NIMBUS_MEDIA_PORT  -> --min/max-media-port pinned to the single allocated
    //                         port (hostNetwork/hostPort model: local bind port ==
    //                         externally reachable port, one session per pod)
    //   NIMBUS_PUBLIC_PORT -> --public-port (external base port; ONLY for the
    //                         NodePort Service offset-remap model — omit when
    //                         bind port already equals the public port)
    //   NIMBUS_MIN_MEDIA_PORT / NIMBUS_MAX_MEDIA_PORT -> explicit range (remap model)
    {
        auto hasFlag = [&](const char* f) {
            for (const auto& a : newArgs) if (a == f) return true;
            return false;
        };
        auto injectFromEnv = [&](const char* env, const char* flag) {
            if (hasFlag(flag)) return;
            const char* v = std::getenv(env);
            if (v && *v) { newArgs.push_back(flag); newArgs.push_back(v); }
        };

        injectFromEnv("NIMBUS_PUBLIC_IP", "--public-ip");
        injectFromEnv("NIMBUS_PUBLIC_PORT", "--public-port");

        // Single allocated media port (hostNetwork bind==public): pin min==max.
        const char* mediaPort = std::getenv("NIMBUS_MEDIA_PORT");
        if (mediaPort && *mediaPort)
        {
            if (!hasFlag("--min-media-port")) { newArgs.push_back("--min-media-port"); newArgs.push_back(mediaPort); }
            if (!hasFlag("--max-media-port")) { newArgs.push_back("--max-media-port"); newArgs.push_back(mediaPort); }
        }
        else
        {
            injectFromEnv("NIMBUS_MIN_MEDIA_PORT", "--min-media-port");
            injectFromEnv("NIMBUS_MAX_MEDIA_PORT", "--max-media-port");
        }
    }

    // Convert --width/--height to --resolution WxH
    if (width > 0 && height > 0)
    {
        newArgs.push_back("--resolution");
        newArgs.push_back(std::to_string(width) + "x" + std::to_string(height));
    }

    // ── Set DISPLAY environment variable ─────────────────────────────────
    // NvFBC DIRECT mode (headless GPU VMs) does NOT need DISPLAY.
    // Only set DISPLAY if explicitly passed via --display CLI arg.
    // If DISPLAY is set, NvFBC auto-selects X11 backend instead of DIRECT.
    // Per NvFBC.h: "If the X display is not specified, NvFBC will use the
    // DIRECT backend" — this is the correct path for cloud gaming VMs.
    if (!display.empty())
    {
#ifndef _WIN32
        setenv("DISPLAY", display.c_str(), 1);
#endif
    }
    // Do NOT default to :0 — NvFBC DIRECT captures DRM scanout without X11

    // ── Build const char** argv for ServerApp::Init ──────────────────────
    std::vector<const char*> cArgs;
    cArgs.reserve(newArgs.size());
    for (const auto& s : newArgs)
    {
        cArgs.push_back(s.c_str());
    }

    // ── Create and initialize ServerAppLinux ──────────────────────────────
    //
    // This runs the full AMD-pattern initialization chain:
    //   OnAppInit     → X11 + CUDA context
    //   InitVideoCapture → NvFBC CUDA capture (dlopen libnvidia-fbc.so.1)
    //   InitVideoCodec   → NVENC encoder (dlopen libnvidia-encode.so.1)
    //   InitAudioCapture → PulseAudio loopback
    //   InitAudioCodec   → Opus encoder
    //   InitNetwork      → WebRTCServerTransportImpl + SignalingHandler
    //   InitStreamer      → AVStreamer (capture thread + all callbacks)
    //   InitControllers   → uinput mouse/keyboard/gamepad
    //
    // After Init(), the server is fully ready. When a browser connects:
    //   WebSocket → SDP offer/answer → ICE → DTLS-SRTP
    //   OnSessionConnected → auto-subscribe video
    //   AVStreamer::OnVideoStreamSubscribed → start capture thread
    //   NvFBCCapture::GrabFrame → NVENC encode → WebRTC RTP → browser

    // ── Create and initialize the platform ServerApp ─────────────────────
    //
    // ServerAppPlatform resolves to ServerAppWin on Windows, ServerAppLinux on
    // Linux (selected via #ifdef above). Both run the full AMD-pattern chain:
    //   OnAppInit     → display/DXGI + CUDA context
    //   InitVideoCapture → NvFBC CUDA capture
    //   InitVideoCodec   → NVENC encoder (H.264/HEVC/AV1)
    //   InitAudioCapture → ALSA loopback (Linux) / WASAPI loopback (Windows)
    //   InitAudioCodec   → Opus encoder
    //   InitNetwork      → WebRTCServerTransportImpl + SignalingHandler
    //   InitStreamer      → AVStreamer (capture thread + all callbacks)
    //   InitControllers   → uinput (Linux) / SendInput+ViGEm (Windows) injectors

    nsdk::ServerAppPlatform app;
    auto status = app.Init(static_cast<int>(cArgs.size()), cArgs.data());

    if (status != nsdk::ServerApp::EStatus::OK)
    {
        std::cerr << "[NimbusStreamServer] ERROR: ServerApp::Init() failed\n";
        app.Terminate();
        nsdk::util::Telemetry::Shutdown();
        return 1;
    }

    // ── Capture self-test mode (--selftest N): prove the capture->NVENC
    //    pipeline produces real frames on the NVIDIA vGPU display, then exit.
    //    No WebRTC client / browser wait loop.
    if (app.IsSelfTestMode())
    {
        bool ok = app.RunCaptureSelfTest();
        app.Terminate();
        std::cerr << "[NimbusStreamServer] Self-test " << (ok ? "PASSED" : "FAILED") << ".\n";
        nsdk::util::Telemetry::Shutdown();
        return ok ? 0 : 1;
    }

    std::cerr << "\n[NimbusStreamServer] Server ready!\n"
              << "[NimbusStreamServer] DISPLAY=" << (getenv("DISPLAY") ? getenv("DISPLAY") : "?") << "\n"
              << "[NimbusStreamServer] Waiting for browser connections...\n"
              << "[NimbusStreamServer] Press Ctrl+C to stop.\n\n";

    // ── Run — blocks until SIGTERM/SIGINT ────────────────────────────────
    app.RunServer();

    // ── Graceful shutdown ────────────────────────────────────────────────
    std::cerr << "\n[NimbusStreamServer] Shutting down...\n";
    app.Terminate();
    // Flush + close Sentry so buffered events/breadcrumbs are uploaded before exit.
    nsdk::util::Telemetry::Shutdown();
    std::cerr << "[NimbusStreamServer] Goodbye.\n";

    return 0;
}

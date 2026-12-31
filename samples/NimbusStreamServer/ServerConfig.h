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

#pragma once

#include <cstdint>
#include <string>

namespace nsdk
{
    struct ServerConfig
    {
        // Network
        uint16_t    port            = 1235;
        size_t      maxClients      = 1;

        // Transport selection: "nimbus" (raw UDP/TCP) or "webrtc"
        std::string transport       = "nimbus";

        // WebRTC-specific: signaling WebSocket path
        std::string signalingPath   = "/ws";

        // ── Session identity + signaling authorization ────────────────────────
        //
        // The worker serves exactly one session. Its id binds the per-session
        // stream ticket, labels telemetry, and identifies the worker to the
        // signaling gateway.
        std::string sessionId;

        // DIRECT MODE (development): shared secret used to verify the browser's
        // per-session ticket on the embedded signaling server's WebSocket
        // upgrade. Empty = unauthenticated signaling; only safe on a machine
        // that is not reachable from untrusted networks.
        std::string ticketSecret;

        // Bearer token for mutating control endpoints (/v1/streaming/creds and
        // /endsession). Health/metrics remain read-only and are restricted by
        // the cluster network policy.
        std::string controlToken;

        // GATEWAY MODE (production): when both are set the worker dials the
        // regional signaling gateway OUTBOUND and does not accept inbound
        // signaling at all, so the VM needs no exposed signaling listener.
        std::string signalingUrl;   // wss://<region>.signaling.playnimbuz.com/signal
        std::string workerToken;    // session-scoped JWT grant from the control plane

        // Worker/fleet identity reported at registration.
        std::string region;
        std::string vmId;
        std::string hostId;

        // WebRTC-specific: ICE / TURN configuration
        //
        // NVIDIA NVCF pattern (from streaming-functions.html):
        //   POST /v1/streaming/creds with { "stunIp", "stunPort", "username", "password" }
        //   The streaming app caches these and uses them for TURN allocations.
        //
        // NVIDIA Omniverse pattern (from omni.kit.livestream.webrtc):
        //   ice_servers = [{ urls = ["turn:..."], username = "...", credential = "..." }]
        //   iceTransportPolicy = "relay" to force relay-only mode
        //
        // libwebrtc IceServer struct (api/peer_connection_interface.h):
        //   .urls (vector<string>), .username (string), .password (string)
        //   Note: libwebrtc uses "password", NOT "credential" — the W3C browser
        //   API uses "credential" but the C++ API uses "password".
        //
        // STUN URL (e.g. "stun:stun.l.google.com:19302" or "stun:203.0.113.10:3478")
        std::string stunUrl;
        // TURN URL (e.g. "turn:203.0.113.10:3478" or "turn:turn.nimbusplay.com:3478?transport=tcp")
        std::string turnUrl;
        std::string turnUsername;
        std::string turnCredential;

        // ICE transport policy: "all" (default) or "relay" (force TURN only).
        // NVIDIA Omniverse uses "relay" for cloud deployments behind NAT.
        // "relay" guarantees all media flows through TURN — useful when host
        // candidates expose private IPs that remote peers can't reach.
        // "all" allows host + srflx + relay candidates (lower latency when possible).
        std::string iceTransportPolicy = "all";

        // WebRTC-specific: media port range (NVIDIA NVCF: 47998-48020)
        uint16_t    minMediaPort    = 47998;
        uint16_t    maxMediaPort    = 48020;

        // WebRTC-specific: public IP for ICE host candidates
        // When set, libwebrtc will advertise this IP instead of private IPs.
        std::string publicIp;

        // WebRTC-specific: public/external UDP port the host candidate is
        // reachable on, when it differs from the local bind port (e.g. behind a
        // Kubernetes NodePort that remaps 47998 -> 31998). 0 = same as bind port.
        // Used together with a single-port media range (minMediaPort==maxMediaPort).
        uint16_t    publicPort      = 0;

        // Video
        std::string videoCodec      = "h264";       // h264, hevc, av1
        // Player-selected 1080p60 ceiling. The WebRTC sender starts at this
        // ceiling and ABR may lower it only on measured congestion; it must not
        // silently replace the requested quality setting with a 5 Mbps cap.
        int64_t     videoBitrate    = 20000000;     // 20 Mbps
        int32_t     fps             = 60;
        // Highest frame rate the player may switch to mid-session (the plan
        // entitlement). Never below `fps`.
        int32_t     maxFps          = 240;
        int32_t     resolutionW     = 1920;
        int32_t     resolutionH     = 1080;
        // Highest resolution the player may switch to mid-session (the plan
        // entitlement), as WxH on the 720p/1080p/1440p/2160p ladder.
        int32_t     maxResolutionW  = 3840;
        int32_t     maxResolutionH  = 2160;

        // Audio
        std::string audioCodec      = "opus";       // opus, pcm
        int64_t     audioBitrate    = 256000;
        int32_t     audioSampleRate = 48000;
        int32_t     audioChannels   = 2;

        // Security
        bool        encrypted       = false;
        std::string passphrase;

        // QoS / ABR
        // ENTERPRISE ADAPTIVE POLICY (GeForce NOW / NVIDIA-patent model):
        //   The client-selected quality (fps + bitrate) is the CEILING/target;
        //   the server adapts DOWN from it under congestion and ramps back up
        //   when the link recovers — it never exceeds the ceiling. This is the
        //   verified big-player behaviour:
        //     - GeForce NOW "Custom Streaming Quality": client picks target fps
        //       (60/120) + max bitrate; server treats it as a ceiling.
        //     - NVIDIA US20250039099 + draft-ietf-rmcat-gcc: congestion control
        //       lowers the encoder TARGET BITRATE from measured loss/RTT/jitter.
        //   NimbusPlay's game-stream policy is bitrate-first ABR: preserve
        //   control responsiveness and a stable 60 fps cadence, then adapt
        //   encoder bitrate/resolution to measured client loss, jitter and GCC
        //   feedback. Reducing capture FPS is a last-resort operator policy,
        //   never the default; it makes games feel unplayable during motion.
        bool        qosAdjustBitrate    = true;          // ABR ON: adapt qosMinBitrate..videoBitrate
        bool        qosAdjustFramerate  = false;         // Lock requested FPS by default
        int64_t     qosMinBitrate       = 1500000;       // ABR floor; resolution ladder protects quality below 1080p
        int32_t     qosMinFramerate     = 30;            // Only used when an operator explicitly enables FPS adaptation

        // NvFBC DIRECT capture: target Vulkan application PID (e.g., gamescope).
        // Per NvFBC.h: NVFBC_BACKEND_DIRECT captures any Vulkan app by PID via DBus.
        // Per NVIDIA Capture SDK: "Works on X11, Wayland, and Vulkan direct-to-display."
        // When set, X11/DISPLAY is not required — NvFBC contacts the app via DBus.
        uint32_t    targetPid           = 0;

        // Virtual gamepad policy. The session attachment selects a concrete
        // target only after the active provider creates it successfully:
        //   "auto"  — Xbox -> X360; PS4 and PS5 as playStationAsXbox says.
        //   "xbox"  — X360 only; PS sources are rejected unless
        //             playStationAsXbox is set.
        //   "ds4" / "dualshock4" / "ps" — accepts PS4 and permitted PS5
        //             DS4-compatibility mappings.
        //   "dualsense" / "ds5" / "ps5" — DualSense HID for PS5 sources.
        std::string gamepadType         = "auto";
        // Many PC games only know XInput, so PlayStation controllers become an
        // Xbox 360 one by default. Off ("native"): PS4 -> DS4; PS5 -> DualSense
        // HID when the provider exists, otherwise labelled DS4 compatibility.
        bool        playStationAsXbox   = true;
        // Standard-mapped controllers with no local family match are accepted
        // into negotiation but rejected by default. Set "x360" only for an
        // intentional generic-to-X360 compatibility policy.
        std::string genericGamepadPolicy = "reject";
        // Existing clients that only send GAMEPAD_CONNECT have no source,
        // capability, generation, or acknowledgement fields. Keep their
        // historical X360 path explicit and independently disableable.
        std::string legacyGamepadPolicy  = "x360";
        // PS5 sources prefer DualSense HID. DS4 compatibility is the labelled
        // fallback when that provider cannot create a guest device.
        bool allowDualSenseNative = true;
        bool allowDualSenseDs4Compatibility = true;

        // Capture self-test: when > 0, after Init() the server runs the REAL
        // capture->NVENC path for this many seconds WITHOUT a WebRTC client,
        // prints captured/encoded frame counts + measured FPS, then exits.
        // Proves the NvFBC(DXGI)->NVENC pipeline produces real frames on the
        // NVIDIA vGPU display. 0 = normal server mode (wait for browsers).
        double      selfTestSeconds     = 0.0;

        // Optional path to record the encoded NVENC bitstream during the
        // self-test (raw H.264/H.265 Annex-B). Empty = no recording.
        std::string recordPath;

        // Game seat (Cloud Gaming only). The seat shell publishes its state in
        // this file (sdk/util/seat/SeatState.h). Empty = no seat, e.g. Cloud PC.
        std::string seatStateFile;

        // A session that is for a game ends when none is running for this long
        // (sdk/util/seat/GameWatch.h). 0 = never.
        int32_t     gameStartTimeoutS   = 300;

        // Drop the Windows keys from client input. The game seat has no Start
        // menu or desktop for them to open.
        bool        blockSystemKeys     = false;
    };

} // namespace nsdk

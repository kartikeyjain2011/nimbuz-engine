// SPDX-License-Identifier: GPL-3.0-only
// Parts of this file come from Sunshine (https://github.com/LizardByte/Sunshine),
// Copyright (c) LizardByte and the Sunshine contributors, GPL-3.0-only.
// Changed for the Nimbuz streaming engine by NimbusPlay, 2025-2026.
// This notice goes before any other licence note in this file.

/*
 * NimbusStream SDK -- WebRTC Server Transport Implementation (GStreamer webrtcbin)
 *
 * AMD reference: transport-amd/ServerTransportImpl.cpp
 * Uses GStreamer `webrtcbin` (gst-plugins-bad) instead of libdatachannel.
 *
 * Key points:
 *   - One GstPipeline + webrtcbin per client (WebRTCServerSessionImpl)
 *   - Pre-encoded NALUs are pushed into per-session appsrc; GStreamer
 *     rtph264pay/rtph265pay perform RTP packetization
 *   - Raw S16LE PCM is pushed into per-session appsrc; opusenc encodes Opus
 *   - WebSocket signaling server runs independently for SDP/ICE exchange
 *
 * MIT License -- Copyright (c) 2025 NimbusPlay
 */

#include "WebRTCServerTransportImpl.h"
#include "../transport-nimbus/NLog.h"
#include "video/VideoQualityTuning.h"
#include "IcePolicy.h"

#include <gst/gst.h>

#include <cctype>
#include <cstring>
#include <algorithm>
#include <chrono>
#include <mutex>
#include <map>

namespace
{
    static constexpr const char* LOG_TAG = "WebRTCServerTransport";
    // NimbusPlay product policy. These are local bounds, not GCC or NVENC
    // requirements: rtpgccbwe remains the WebRTC congestion controller.
    static constexpr int64_t kWebRTCProductMinBitrateBps = 1500000;
    static constexpr int64_t kWebRTCDefaultTargetBitrateBps = 10000000;

    // GStreamer one-time init guard (gst_init is idempotent but guard anyway).
    static std::once_flag g_gstTransportInitFlag;
    inline void EnsureGstInit()
    {
        std::call_once(g_gstTransportInitFlag, []() {
            if (!gst_is_initialized())
                gst_init(nullptr, nullptr);
        });
    }
}

namespace
{
    bool IsHevcCodec(std::string codec)
    {
        for (char& c : codec) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return codec == "hevc" || codec == "h265";
    }
}

namespace nsdk::transport_webrtc
{
    using namespace nsdk::transport_common;

    // =========================================================================
    // Constructor / Destructor
    // =========================================================================
    WebRTCServerTransportImpl::WebRTCServerTransportImpl()
    {
        EnsureGstInit();
    }

    WebRTCServerTransportImpl::~WebRTCServerTransportImpl()
    {
        Shutdown();
    }

    // =========================================================================
    // BuildSessionParams -- converts init params to per-session WebRTC config
    //
    // webrtcbin ICE URI formats (verified against the webrtcbin properties doc):
    //   STUN: "stun://hostname:port"
    //   TURN: "turn(s)://username:password@host:port"
    // Our WebRTCServerInitParams::IceServer carries url/username/credential, so
    // we translate "stun:host:port" -> "stun://host:port" and embed TURN creds.
    // =========================================================================
    WebRTCSessionParams WebRTCServerTransportImpl::BuildSessionParams(bool hdr10) const
    {
        WebRTCSessionParams params;

        for (const auto& server : m_params.GetIceServers())
        {
            const std::string& url = server.url;
            if (url.empty()) continue;

            // Detect scheme. webrtcbin wants "stun://" / "turn://" (double slash).
            const bool isTurn = (url.rfind("turn:", 0) == 0) || (url.rfind("turns:", 0) == 0);
            const bool isStun = (url.rfind("stun:", 0) == 0);

            // Normalize "scheme:host" -> "scheme://host" if needed.
            auto normalize = [](const std::string& u, const std::string& scheme) -> std::string {
                // u begins with "<scheme>:"
                std::string rest = u.substr(scheme.size() + 1); // after "scheme:"
                if (rest.rfind("//", 0) == 0)
                    return u; // already has //
                return scheme + "://" + rest;
            };

            if (isStun)
            {
                params.stunServer = normalize(url, "stun");
            }
            else if (isTurn)
            {
                std::string scheme = (url.rfind("turns:", 0) == 0) ? "turns" : "turn";
                std::string norm = normalize(url, scheme);

                // Embed credentials: turn(s)://user:pass@host:port
                if (!server.username.empty())
                {
                    const std::string marker = scheme + "://";
                    std::string hostPart = norm.substr(marker.size());
                    // TURN REST usernames contain ':' and base64 passwords '/',
                    // so both must be percent-encoded inside the URI.
                    const auto escape = [](const std::string& value) {
                        gchar* text = g_uri_escape_string(value.c_str(), nullptr, FALSE);
                        std::string escaped = text ? text : "";
                        g_free(text);
                        return escaped;
                    };
                    norm = marker + escape(server.username) + ":" +
                           escape(server.credential) + "@" + hostPart;
                }
                params.turnServers.push_back(norm);
            }
            else
            {
                // Unknown scheme -- pass through as STUN best-effort.
                params.stunServer = url;
            }
        }

        params.relayOnly =
            (m_params.GetIceTransportPolicy() == WebRTCServerInitParams::IceTransportPolicy::RELAY);

        params.videoCodec    = hdr10 ? "HEVC" : m_params.GetVideoCodec();
        params.hdr10         = hdr10;
        params.targetBitrate = m_params.GetTargetBitrate();
        params.targetFps     = m_params.GetTargetFPS();
        {
            std::lock_guard<std::mutex> lock(m_videoInitMutex);
            params.videoInitBlock = m_videoInitBlock[IsHevcCodec(params.videoCodec) ? 1 : 0];
        }

        // ICE host-candidate port range + public IP, applied to the ice-agent
        // in WebRTCServerSessionImpl::ApplyIceConfig (GStreamer GstWebRTCICE
        // min-rtp-port/max-rtp-port properties + add-local-ip-address signal).
        params.minMediaPort  = m_params.GetMinMediaPort();
        params.maxMediaPort  = m_params.GetMaxMediaPort();
        params.publicIp      = m_params.GetPublicIp();
        params.publicPort    = m_params.GetPublicPort();

        return params;
    }

    // =========================================================================
    // ApplyStreamingCreds -- NVCF POST /v1/streaming/creds (streaming-functions 1:1)
    //
    // The orchestrator (our api-gateway BFF) injects per-session STUN/TURN access
    // details + credentials before the browser connects. We cache them on m_params
    // so the next CreateSession() -> BuildSessionParams() applies them to webrtcbin
    // (stun-server / add-turn-server) plus the ICE transport policy. This is the
    // NVIDIA NVCF "creds" pattern: the streaming app caches the details in memory
    // and uses them for the STUN/TURN allocations when the stream request comes.
    // =========================================================================
    bool WebRTCServerTransportImpl::ApplyStreamingCreds(
        const std::string& stunUrl,
        const std::string& turnUrl,
        const std::string& turnUsername,
        const std::string& turnCredential,
        const std::string& iceTransportPolicy)
    {
        if (iceTransportPolicy == "nohost" || iceTransportPolicy == "no_host")
        {
            // GStreamer webrtcbin/libnice does not expose a supported
            // host-candidate suppression policy in this implementation. Never
            // silently treat "nohost" as "all" and leak the host address.
            NLog::Error(LOG_TAG,
                        "ICE policy '%s' is unsupported; use 'all' or 'relay'",
                        iceTransportPolicy.c_str());
            return false;
        }

        std::lock_guard<std::recursive_mutex> lock(m_sessionMutex);

        // Rebuild the ICE server list from the injected creds. We only clear and
        // repopulate when at least one server URL was supplied, so an
        // iceTransportPolicy-only update does not wipe a previously-pushed list.
        if (!stunUrl.empty() || !turnUrl.empty())
        {
            m_params.ClearIceServers();
            if (!stunUrl.empty())
                m_params.AddIceServer(stunUrl);
            if (!turnUrl.empty())
                m_params.AddIceServer(turnUrl, turnUsername, turnCredential);
        }

        // ICE transport policy resolution. When the orchestrator passes "auto"
        // (or omits the policy but supplies TURN creds), defer to the VIOS
        // NAT-type decision matrix via IcePolicy: without concrete client NAT
        // info at creds-time we keep policy=ALL (direct preferred) and rely on
        // the provisioned TURN relay as fallback. An explicit "all"/"relay" from
        // the orchestrator is honored verbatim (it already ran IcePolicy with the
        // per-session NAT hints it collected).
        if (iceTransportPolicy == "auto" ||
            (iceTransportPolicy.empty() && !turnUrl.empty()))
        {
            const IceDecision d = IcePolicy::DefaultProvisionTurn();
            m_params.SetIceTransportPolicyFromString(IcePolicy::PolicyToString(d.policy));
            NLog::Info(LOG_TAG, "ICE policy auto -> %s (%s)",
                       IcePolicy::PolicyToString(d.policy), d.rationale);
        }
        else if (!iceTransportPolicy.empty())
        {
            m_params.SetIceTransportPolicyFromString(iceTransportPolicy);
        }

        NLog::Info(LOG_TAG,
                   "NVCF creds applied: stun=%s turn=%s policy=%s (ice servers now=%zu)",
                   stunUrl.empty() ? "(unchanged)" : stunUrl.c_str(),
                   turnUrl.empty() ? "(unchanged)" : turnUrl.c_str(),
                   iceTransportPolicy.empty() ? "(unchanged)" : iceTransportPolicy.c_str(),
                   m_params.GetIceServers().size());

        // Mirror the browser-facing ICE list to the signaling handler so the
        // join-ack path (when used) advertises the same servers the BFF gave the
        // browser. Server-side webrtcbin and the browser must agree on TURN.
        if (m_signalingHandler && (!stunUrl.empty() || !turnUrl.empty()))
        {
            std::string json = "[";
            bool first = true;
            for (const auto& s : m_params.GetIceServers())
            {
                if (!first) json += ",";
                first = false;
                json += "{\"urls\":\"" + s.url + "\"";
                if (!s.username.empty())
                    json += ",\"username\":\"" + s.username + "\",\"credential\":\"" + s.credential + "\"";
                json += "}";
            }
            json += "]";
            m_signalingHandler->SetIceServers(json);
        }

        return m_running.load();
    }

    // =========================================================================
    // EndStreamingSession -- NVCF POST /v1/streaming/endsession
    //
    // End-of-session lifecycle hook. Disconnects every active session; the
    // single-session container then drains and (if ExitAfterDisconnect is set)
    // exits so the orchestrator can recycle the pod.
    // =========================================================================
    void WebRTCServerTransportImpl::EndStreamingSession()
    {
        NLog::Info(LOG_TAG, "NVCF endsession requested -- disconnecting all sessions");
        DisconnectAllSessions();
    }

    // =========================================================================
    // Start
    // =========================================================================
    Result WebRTCServerTransportImpl::Start(const ServerInitParameters& params)
    {
        if (m_running.load())
            return Result::ALREADY_RUNNING;

        // Copy params (downcast to our WebRTC-specific type)
        const auto* webrtcParams = dynamic_cast<const WebRTCServerInitParams*>(&params);
        if (!webrtcParams)
        {
            NLog::Error(LOG_TAG, "Start: invalid params (expected WebRTCServerInitParams)");
            return Result::INVALID_ARG;
        }
        m_params = *webrtcParams;

        // Same rule as ApplyStreamingCreds: never treat "nohost" as "all".
        if (m_params.GetIceTransportPolicy() ==
            WebRTCServerInitParams::IceTransportPolicy::NO_HOST)
        {
            NLog::Error(LOG_TAG, "ICE policy 'nohost' is unsupported; use 'all' or 'relay'");
            return Result::INVALID_ARG;
        }

        // Store callbacks
        m_cmCallback    = params.GetConnectionManagerCallback();
        m_vsCallback    = params.GetVideoSenderCallback();
        m_statsCallback = params.GetVideoStatsCallback();
        m_asCallback    = params.GetAudioSenderCallback();
        m_icCallback    = params.GetInputControllerCallback();
        m_appCallback   = params.GetAppCallback();

        // Set stream resolution from params
        m_streamResolution.width.store(m_params.GetWidth());
        m_streamResolution.height.store(m_params.GetHeight());

        NLog::Info(LOG_TAG, "Starting WebRTC transport (GStreamer webrtcbin)");
        NLog::Info(LOG_TAG, "  Signaling port: %d", m_params.GetSignalingPort());
        NLog::Info(LOG_TAG, "  Media ports: %d-%d",
                   m_params.GetMinMediaPort(), m_params.GetMaxMediaPort());
        NLog::Info(LOG_TAG, "  Resolution: %dx%d @ %.0f fps",
                   m_params.GetWidth(), m_params.GetHeight(), m_params.GetTargetFPS());
        NLog::Info(LOG_TAG, "  Max sessions: %u", m_params.GetMaxSessions());

        // Gateway mode is requested when the orchestrator supplied both a
        // gateway URL and a worker grant. Refuse to silently fall back to the
        // embedded server in that case: the fallback listens for INBOUND
        // signaling, which in a gateway deployment is both unreachable and an
        // unintended exposure. Failing here surfaces the misconfiguration at
        // startup instead of as a session that never negotiates.
        if (m_params.UseCentralizedSignaling())
        {
            if (m_params.GetControlToken().empty())
            {
                NLog::Error(LOG_TAG,
                    "Gateway signaling requires STREAM_CONTROL_TOKEN; refusing "
                    "to expose an unauthenticated embedded WebSocket listener.");
                return Result::INVALID_ARG;
            }
#ifdef NSDK_HAS_CENTRAL_SIGNALING
            NLog::Info(LOG_TAG, "Signaling: gateway mode -> %s",
                       m_params.GetGatewayUrl().c_str());
#else
            NLog::Error(LOG_TAG,
                "Gateway signaling requested (%s) but this binary was built without "
                "the gateway client. Rebuild with -DNSDK_ENABLE_CENTRAL_SIGNALING=ON, "
                "or clear SIGNALING_URL/WORKER_TOKEN to use direct mode.",
                m_params.GetGatewayUrl().c_str());
            return Result::NOT_SUPPORTED;
#endif
        }

        // Start signaling server
        m_signalingHandler = std::make_unique<SignalingHandler>(this);

        // Per-session authorization on the WebSocket upgrade. Without a secret
        // the embedded server accepts any client that can reach the port, which
        // is only acceptable for local development — SetTicketAuth logs loudly
        // in that case.
        // In gateway mode the embedded listener is health/control only. Lock
        // its WebSocket upgrade behind the private per-session control token so
        // no browser can bypass the gateway by dialing the VM directly.
        const std::string& embeddedTicketSecret =
            m_params.UseCentralizedSignaling() ? m_params.GetControlToken()
                                               : m_params.GetTicketSecret();
        m_signalingHandler->SetTicketAuth(embeddedTicketSecret, m_params.GetSessionId(), m_params.GetVmId());
        m_signalingHandler->SetControlToken(m_params.GetControlToken());

        if (!m_signalingHandler->Start(m_params.GetSignalingPort(), m_params.GetSignalingPath()))
        {
            NLog::Error(LOG_TAG, "Failed to start signaling server on port %d",
                        m_params.GetSignalingPort());
            return Result::PORT_BUSY;
        }

#ifdef NSDK_HAS_CENTRAL_SIGNALING
        if (m_params.UseCentralizedSignaling())
        {
            m_centralSignaling = std::make_unique<CentralizedSignalingClient>(this);

            // Browser joined → create a fresh webrtcbin session and generate the
            // server offer for this negotiation generation.
            m_centralSignaling->SetOnPeerJoined([this](const std::string& clientId, bool hdr10) {
                WebRTCServerSessionImpl::Ptr previous;
                {
                    std::lock_guard<std::recursive_mutex> lock(m_sessionMutex);
                    previous = m_gatewaySession;
                    m_gatewaySession.reset();
                }
                if (previous)
                    DestroySession(previous);

                auto session = CreateSession({clientId.empty() ? "browser" : clientId, true, hdr10});
                if (!session)
                {
                    NLog::Error(LOG_TAG, "Gateway peer joined but session creation failed");
                    return;
                }

                session->SetIceCandidateCallback(
                    [this](const std::string& candidate,
                           const std::string& sdpMid,
                           int sdpMLineIndex) {
                        if (m_centralSignaling)
                            m_centralSignaling->SendIceCandidate(
                                candidate, sdpMid, sdpMLineIndex);
                    });

                {
                    std::lock_guard<std::recursive_mutex> lock(m_sessionMutex);
                    m_gatewaySession = session;
                }

                const std::string offer = session->GetLocalOffer();
                if (offer.empty() || !m_centralSignaling->SendOffer(offer))
                {
                    NLog::Error(LOG_TAG, "Failed to generate/send gateway offer");
                    {
                        std::lock_guard<std::recursive_mutex> lock(m_sessionMutex);
                        if (m_gatewaySession == session)
                            m_gatewaySession.reset();
                    }
                    DestroySession(session);
                }
            });

            m_centralSignaling->SetOnAnswer([this](const std::string& sdp) {
                WebRTCServerSessionImpl::Ptr session;
                {
                    std::lock_guard<std::recursive_mutex> lock(m_sessionMutex);
                    session = m_gatewaySession;
                }
                if (!session || sdp.empty() ||
                    !session->SetRemoteDescription("answer", sdp))
                {
                    NLog::Error(LOG_TAG, "Failed to apply gateway answer");
                }
            });

            m_centralSignaling->SetOnIceCandidate(
                [this](const std::string& candidate,
                       const std::string& sdpMid,
                       int sdpMLineIndex) {
                    WebRTCServerSessionImpl::Ptr session;
                    {
                        std::lock_guard<std::recursive_mutex> lock(m_sessionMutex);
                        session = m_gatewaySession;
                    }
                    if (session)
                        session->AddIceCandidate(candidate, sdpMid, sdpMLineIndex);
                });

            m_centralSignaling->SetOnPeerLeft([this](const std::string& reason) {
                WebRTCServerSessionImpl::Ptr session;
                {
                    std::lock_guard<std::recursive_mutex> lock(m_sessionMutex);
                    session = m_gatewaySession;
                    m_gatewaySession.reset();
                }
                if (session)
                    DestroySession(session);
                NLog::Info(LOG_TAG, "Gateway peer left: %s", reason.c_str());
            });

            m_centralSignaling->SetOnError([](const std::string& error) {
                NLog::Error(LOG_TAG, "Central signaling error: %s", error.c_str());
            });

            CentralizedSignalingConfig cfg;
            cfg.signalingUrl = m_params.GetGatewayUrl();
            cfg.workerToken = m_params.GetWorkerToken();
            cfg.sessionId = m_params.GetSessionId();
            cfg.vmId = m_params.GetVmId();
            cfg.hostId = m_params.GetHostId();
            cfg.region = m_params.GetRegion();
            cfg.publicIp = m_params.GetPublicIp();
            cfg.codecs = {m_params.GetVideoCodec()};
            cfg.maxResolution =
                std::to_string(m_params.GetWidth()) + "x" +
                std::to_string(m_params.GetHeight());
            cfg.maxBitrate = m_params.GetTargetBitrate();

            if (!m_centralSignaling->Start(cfg))
            {
                NLog::Error(LOG_TAG, "Failed to start centralized signaling client");
                m_signalingHandler->Stop();
                m_signalingHandler.reset();
                m_centralSignaling.reset();
                return Result::SIGNALING_ERROR;
            }
        }
#endif

        // Start stats collection thread
        m_statsRunning.store(true);
        m_statsThread = std::thread([this]() {
            while (m_statsRunning.load())
            {
                std::this_thread::sleep_for(std::chrono::seconds(1));
                if (!m_statsRunning.load()) break;

                // CollectStats calls into the application, which has its own
                // locks, so it must not run under m_sessionMutex.
                std::vector<WebRTCServerSessionImpl::Ptr> connected;
                {
                    std::lock_guard<std::recursive_mutex> lock(m_sessionMutex);
                    for (auto& [handle, session] : m_sessions)
                    {
                        if (session && session->IsConnected())
                            connected.push_back(session);
                    }
                }
                for (auto& session : connected)
                    session->CollectStats();
            }
        });

        // ── WebRTC direct bitrate policy ───────────────────────────────────────
        // GStreamer's rtpgccbwe owns WebRTC congestion control. ABREngine is
        // used here only to retain the product min/max policy, telemetry, and
        // the bitrate-only encoder callback; its independent statistics-driven
        // controller is disabled for this transport.
        {
            m_abrEngine = std::make_unique<nsdk::video::ABREngine>();
            nsdk::video::ABREngine::InitParams abrParams;
            abrParams.minBitrateBps     = kWebRTCProductMinBitrateBps;
            abrParams.maxBitrateBps     = std::max(
                kWebRTCProductMinBitrateBps,
                static_cast<int64_t>(m_params.GetTargetBitrate()
                    ? m_params.GetTargetBitrate()
                    : kWebRTCDefaultTargetBitrateBps));
            abrParams.strategy          = nsdk::video::ABREngine::Strategy::ADJUST_VIDEOBITRATE;
            abrParams.statsBasedABREnabled = false;
            // Resolution reconfiguration must be coordinated with the active
            // capture topology, encoder, and SDP/init block. That path is not
            // yet marshalled onto the capture thread, so do not advertise an
            // adaptive resolution feature that silently discards width/height.
            // Bitrate-first ABR remains active and preserves 60 fps.
            abrParams.enableResolutionScaling = false;
            // Do not combine rtpgccbwe with this engine's legacy GCC/loss
            // policy. ApplyWebRTCEstimatedBitrate() accepts the documented
            // combined estimate directly.
            abrParams.useGCCBandwidth   = false;
            m_abrEngine->Init(abrParams);
            m_abrEngine->SetMaxResolution(
                static_cast<uint32_t>(m_params.GetWidth()),
                static_cast<uint32_t>(m_params.GetHeight()));

            // Provisioned ABR ladder from the NVIDIA VIOS-derived per-resolution
            // bitrate curves (VideoQualityTuning). Capped to the session's
            // configured height so a 1080p session never advertises a 4K rung.
            // Profiles are ascending-by-bitrate as ABREngine::SetProfiles requires.
            {
                const uint32_t fps = static_cast<uint32_t>(m_params.GetTargetFPS());
                const uint32_t maxHeight = static_cast<uint32_t>(m_params.GetHeight());
                auto profiles = nsdk::video::VideoQualityTuning::BuildABRProfileLadder(
                    fps > 0 ? fps : 60u,
                    maxHeight > 0 ? maxHeight : 2160u);
                if (!profiles.empty())
                {
                    m_abrEngine->SetProfiles(profiles);
                    NLog::Info(LOG_TAG, "  ABR ladder: %zu VIOS-derived profiles "
                               "(cap=%up@%ufps, top=%s %u bps)",
                               profiles.size(), maxHeight, fps,
                               profiles.back().label,
                               (unsigned)profiles.back().bitrateBps);
                }
            }

            // Direct rtpgccbwe estimates reach NvEncReconfigureEncoder through
            // this existing bitrate-only callback.
            m_abrEngine->SetReconfigureCallback(
                [this](const nsdk::video::ABREngine::ReconfigureRequest& req) {
                    if (m_vsCallback) {
                        m_vsCallback->OnBitrateChangeReceiverRequest(
                            m_primarySessionHandle.load(), DEFAULT_STREAM,
                            static_cast<int64_t>(req.bitrateBps));
                    }
                });

            NLog::Info(LOG_TAG, "  WebRTC bitrate policy: rtpgccbwe direct "
                       "(product range=[%lld-%lld] bps, stats-controller=disabled, "
                       "resScale=%d)",
                       (long long)abrParams.minBitrateBps,
                       (long long)abrParams.maxBitrateBps,
                       abrParams.enableResolutionScaling ? 1 : 0);
        }

        // QoS metrics exporter (VIOS-derived observability). Config comes from
        // env (NIMBUS_QOS_* / NIMBUS_PROMETHEUS*); the sampler pulls the ABR
        // telemetry snapshot on the capture cadence and renders Prometheus text
        // served by the signaling handler at GET /metrics. Start()s to a no-op
        // when NIMBUS_QOS_MONITORING=0 or the ABR engine is absent.
        {
            auto qosCfg = nsdk::util::QoSObservabilityConfig::FromEnv();
            m_metricsExporter = std::make_unique<nsdk::util::QoSMetricsExporter>(qosCfg);

            if (m_abrEngine)
            {
                nsdk::video::ABREngine* abr = m_abrEngine.get();
                m_metricsExporter->Start(
                    [abr]() { return abr->GetTelemetrySnapshot(); },
                    m_params.GetSessionId(), m_params.GetVmId());
                NLog::Info(LOG_TAG,
                           "  QoS exporter: %s (capture=%us publish=%us prometheus_port=%u)",
                           qosCfg.enableQoSMonitoring ? "ACTIVE" : "disabled",
                           qosCfg.qosCaptureIntervalSec, qosCfg.qosPublishIntervalSec,
                           qosCfg.prometheusPort);
            }
        }

        m_running.store(true);
        m_ready.store(true);

        NLog::Info(LOG_TAG, "WebRTC transport started (GStreamer webrtcbin)");
        return Result::OK;
    }

    // =========================================================================
    // Shutdown
    // =========================================================================
    Result WebRTCServerTransportImpl::Shutdown()
    {
        if (!m_running.exchange(false))
            return Result::NOT_RUNNING;

        NLog::Info(LOG_TAG, "Shutting down WebRTC transport");

        m_ready.store(false);

        // Stop stats thread
        m_statsRunning.store(false);
        if (m_statsThread.joinable())
            m_statsThread.join();

#ifdef NSDK_HAS_CENTRAL_SIGNALING
        // Stop outbound callbacks before tearing down sessions or the embedded
        // health/control listener. Otherwise an in-flight PEER_LEFT can race
        // DisconnectAllSessions() and destroy the same session twice.
        if (m_centralSignaling)
        {
            m_centralSignaling->Stop();
            m_centralSignaling.reset();
        }
        {
            std::lock_guard<std::recursive_mutex> lock(m_sessionMutex);
            m_gatewaySession.reset();
        }
#endif

        // Stop signaling
        if (m_signalingHandler)
            m_signalingHandler->Stop();

        // Close all sessions. The handler outlives them because a disconnect
        // callback may still queue its session for teardown.
        DisconnectAllSessions();
        m_signalingHandler.reset();

        // Stop QoS exporter BEFORE the ABR engine it samples is torn down, so
        // the sampler thread cannot call GetTelemetrySnapshot() on a dead engine.
        if (m_metricsExporter)
        {
            m_metricsExporter->Stop();
            m_metricsExporter.reset();
        }

        // Terminate ABR engine
        if (m_abrEngine)
        {
            m_abrEngine->Terminate();
            m_abrEngine.reset();
        }

        NLog::Info(LOG_TAG, "WebRTC transport shut down");
        return Result::OK;
    }

    // =========================================================================
    // Session management
    // =========================================================================
    size_t WebRTCServerTransportImpl::GetActiveConnectionCount() const noexcept
    {
        std::lock_guard<std::recursive_mutex> lock(m_sessionMutex);
        size_t count = 0;
        for (const auto& [h, s] : m_sessions)
        {
            if (s && s->IsConnected()) ++count;
        }
        return count;
    }

    bool WebRTCServerTransportImpl::IsSessionActive(SessionHandle session) const noexcept
    {
        std::lock_guard<std::recursive_mutex> lock(m_sessionMutex);
        auto it = m_sessions.find(session);
        return (it != m_sessions.end() && it->second && it->second->IsConnected());
    }

    Result WebRTCServerTransportImpl::Disconnect(SessionHandle session) noexcept
    {
        WebRTCServerSessionImpl::Ptr target;
        {
            std::lock_guard<std::recursive_mutex> lock(m_sessionMutex);
            auto it = m_sessions.find(session);
            if (it == m_sessions.end())
                return Result::NOT_FOUND;
            target = std::move(it->second);
            m_sessions.erase(it);
        }
        // See DisconnectAllSessions for why this runs without the lock.
        DestroySession(std::move(target));
        return Result::OK;
    }

    Result WebRTCServerTransportImpl::DisconnectAllSessions() noexcept
    {
        // Close() waits for GStreamer threads whose callbacks take m_sessionMutex,
        // so holding it here can deadlock.
        std::map<SessionHandle, WebRTCServerSessionImpl::Ptr> sessions;
        {
            std::lock_guard<std::recursive_mutex> lock(m_sessionMutex);
            sessions.swap(m_sessions);
        }
        for (auto& entry : sessions)
            DestroySession(std::move(entry.second));
        return Result::OK;
    }

    SessionHandle WebRTCServerTransportImpl::AllocateSessionHandle()
    {
        return m_nextSessionHandle.fetch_add(1);
    }

    // =========================================================================
    // CreateSession -- called by SignalingHandler when a new client connects
    // =========================================================================
    WebRTCServerSessionImpl::Ptr WebRTCServerTransportImpl::CreateSession(
        const ClientRequest& request, bool* busy)
    {
        const std::string& clientID = request.clientID;
        if (busy) *busy = false;

        // Admission control. The count check and the reservation must happen
        // under one lock: two clients arriving on the signaling thread within
        // the same instant would otherwise both observe a free slot and both be
        // admitted, putting two encoders on a single-seat GPU VM.
        SessionHandle handle = 0;
        std::vector<WebRTCServerSessionImpl::Ptr> evicted;
        {
            std::lock_guard<std::recursive_mutex> lock(m_sessionMutex);
            if (m_sessions.size() >= m_params.GetMaxSessions())
            {
                // Free exactly one seat: the player's own previous session, else
                // a dead one, else (authorized only) the oldest. A null entry is
                // a session still being built and is never taken.
                auto victim = m_sessions.end();
                int victimRank = 0;
                for (auto it = m_sessions.begin(); it != m_sessions.end(); ++it)
                {
                    if (!it->second) continue;
                    const int rank = it->second->GetClientID() == clientID ? 3
                        : it->second->IsAbandoned() ? 2 : request.authorized ? 1 : 0;
                    if (rank > victimRank)
                    {
                        victim = it;
                        victimRank = rank;
                    }
                }
                if (victim == m_sessions.end())
                {
                    NLog::Warning(LOG_TAG,
                        "All %u seats are in use; %s was told the session is busy",
                        m_params.GetMaxSessions(), clientID.c_str());
                    if (busy) *busy = true;
                    return nullptr;
                }
                evicted.push_back(victim->second);
                m_sessions.erase(victim);
            }

            handle = AllocateSessionHandle();
            // Reserve the slot immediately so a concurrent CreateSession sees a
            // full table while this session is still being built.
            m_sessions[handle] = nullptr;
        }

        for (auto& session : evicted)
        {
            if (!session)
                continue;
            NLog::Warning(LOG_TAG, "Evicting session %lld to admit %s",
                          (long long)session->GetHandle(), clientID.c_str());
            // ServerApp keeps its own m_activeSessions set. Notify it before
            // OnConnectionRequest for the new client, or it still refuses.
            if (m_cmCallback && session->TryMarkDisconnectNotified())
            {
                m_cmCallback->OnClientDisconnected(
                    session->GetHandle(),
                    ServerTransport::ConnectionManagerCallback::DisconnectReason::CLIENT_DISCONNECTED);
            }
            if (m_signalingHandler)
            {
                m_signalingHandler->NotifyReplaced(session->GetHandle());
                m_signalingHandler->RequestTeardown(session);
            }
            else
                session->Close();
        }

        // Any failure past this point must release the reservation, or the seat
        // leaks and the VM refuses every future client.
        auto releaseReservation = [this, handle]() {
            std::lock_guard<std::recursive_mutex> lock(m_sessionMutex);
            auto it = m_sessions.find(handle);
            if (it != m_sessions.end() && !it->second)
                m_sessions.erase(it);
        };

        // Check connection manager callback
        if (m_cmCallback)
        {
            auto action = m_cmCallback->OnConnectionRequest(
                handle, clientID.c_str(),
                ConnectionManagerCallback::ClientRole::CONTROLLER);
            if (action == ConnectionManagerCallback::ClientAction::REFUSE)
            {
                NLog::Info(LOG_TAG, "Connection refused by application for client %s",
                           clientID.c_str());
                releaseReservation();
                return nullptr;
            }
        }

        if (m_vsCallback)
            m_vsCallback->OnSessionStart(DEFAULT_STREAM,
                { request.limit.width, request.limit.height, request.limit.fps },
                { request.start.width, request.start.height, request.start.fps });

        // Build per-session GStreamer WebRTC config (STUN/TURN/codec/bitrate)
        // The encoder is shared, so HDR10 is only offered on single-player VMs.
        const bool hdr10 = m_vsCallback && m_vsCallback->OnDynamicRangeRequest(
            DEFAULT_STREAM, request.hdr10 && m_params.GetMaxSessions() == 1);
        WebRTCSessionParams sessionParams = BuildSessionParams(hdr10);

        // Create session
        auto session = std::make_shared<WebRTCServerSessionImpl>(handle, this, sessionParams);

        // A session whose GStreamer pipeline failed to build can never produce
        // an offer or carry media. Registering it would consume the VM's only
        // seat and make every subsequent client fail with "session refused",
        // while health checks still report the server as up.
        if (!session->IsPipelineReady())
        {
            NLog::Error(LOG_TAG,
                        "Session %lld: pipeline unavailable, refusing client %s",
                        (long long)handle, clientID.c_str());
            releaseReservation();
            // The application counted this client in OnConnectionRequest.
            if (m_cmCallback)
            {
                m_cmCallback->OnClientDisconnected(
                    handle,
                    ServerTransport::ConnectionManagerCallback::DisconnectReason::CLIENT_DISCONNECTED);
            }
            return nullptr;
        }

        session->SetClientID(clientID);
        session->SetForGame(request.game);

        if (!m_params.GetPublicIp().empty())
            session->SetPublicIp(m_params.GetPublicIp());
        if (m_params.GetPublicPort() != 0)
            session->SetPublicPort(m_params.GetPublicPort());

        // Store session
        {
            std::lock_guard<std::recursive_mutex> lock(m_sessionMutex);
            m_sessions[handle] = session;
        }

        // SDP is generated immediately after CreateSession returns, but the
        // normal OnSessionConnected callback happens only after SDP/ICE has
        // completed. Ask the video sender to register this session now solely
        // to publish its already-available SPS/PPS cache into this transport;
        // SendVideoFrame remains gated on DTLS connection, so no media is sent
        // early. Without this pre-offer bootstrap, the first H.264 offer has
        // only a generic packetization-mode and browsers must guess the profile.
        bool needsVideoInit = false;
        {
            std::lock_guard<std::mutex> lock(m_videoInitMutex);
            needsVideoInit = m_videoInitBlock[session->CarriesHevc() ? 1 : 0].empty();
        }
        if (needsVideoInit && m_vsCallback)
            m_vsCallback->OnVideoStreamSubscribed(handle, DEFAULT_STREAM);

        std::vector<uint8_t> videoInitBlock;
        {
            std::lock_guard<std::mutex> lock(m_videoInitMutex);
            videoInitBlock = m_videoInitBlock[session->CarriesHevc() ? 1 : 0];
        }
        if (!videoInitBlock.empty())
        {
            if (!session->SetVideoOfferInitBlock(
                    videoInitBlock.data(), videoInitBlock.size()))
            {
                NLog::Warning(LOG_TAG,
                    "Session %lld: could not apply cached video initialization to SDP; "
                    "continuing with negotiated RTP codec preferences",
                    (long long)handle);
            }
        }
        else if (!session->CarriesHevc())
        {
            NLog::Warning(LOG_TAG,
                "Session %lld: no H.264 initialization block available before offer; "
                "continuing with generic RTP codec preferences",
                (long long)handle);
        }

        NLog::Info(LOG_TAG, "Session %lld created for client %s (%s)",
                   (long long)handle, clientID.c_str(), hdr10 ? "HDR10" : "SDR");
        return session;
    }

    WebRTCServerSessionImpl::Ptr WebRTCServerTransportImpl::GetSession(SessionHandle handle)
    {
        std::lock_guard<std::recursive_mutex> lock(m_sessionMutex);
        auto it = m_sessions.find(handle);
        if (it != m_sessions.end())
            return it->second;
        return nullptr;
    }

    // =========================================================================
    // DestroySession -- called by SignalingHandler when WebSocket closes
    // before ICE completes. Ensures application-level cleanup happens even
    // if the PeerConnection never reached "connected" state.
    // =========================================================================
    void WebRTCServerTransportImpl::DestroySession(WebRTCServerSessionImpl::Ptr session)
    {
        if (!session) return;

        SessionHandle handle = session->GetHandle();
        NLog::Info(LOG_TAG, "DestroySession %lld (was connected: %s)",
                   (long long)handle, session->IsConnected() ? "yes" : "no");

        // Seat release is also done from EnqueueTeardown so a reconnect is
        // not refused while this Close() still blocks the teardown worker.
        ReleaseSessionSeat(handle);

        // Close the session (PeerConnection, tracks, channels)
        session->Close();

        // If the session was never connected, OnSessionDisconnected was never
        // called by the PeerConnection state callback. We must call it now
        // to ensure the application cleans up m_activeSessions. The one-shot
        // TryMarkDisconnectNotified guard is what keeps this exactly-once: both
        // this path and OnSessionDisconnected can run for the same handle, and
        // notifying twice made the application decrement its active-session
        // count twice for a single client.
        if (m_cmCallback && session->TryMarkDisconnectNotified())
        {
            m_cmCallback->OnClientDisconnected(
                handle,
                ServerTransport::ConnectionManagerCallback::DisconnectReason::CLIENT_DISCONNECTED);
        }
    }

    void WebRTCServerTransportImpl::ReleaseSessionSeat(SessionHandle handle)
    {
        WebRTCServerSessionImpl::Ptr session;
        {
            std::lock_guard<std::recursive_mutex> lock(m_sessionMutex);
            auto it = m_sessions.find(handle);
            if (it == m_sessions.end()) return;
            session = std::move(it->second);
            m_sessions.erase(it);
        }

        // The application keeps its own client count, so it has to hear about the
        // free seat now rather than after Close(), or it refuses the reconnect.
        if (m_cmCallback && session && session->TryMarkDisconnectNotified())
        {
            m_cmCallback->OnClientDisconnected(
                handle,
                ServerTransport::ConnectionManagerCallback::DisconnectReason::CLIENT_DISCONNECTED);
        }
    }

    // =========================================================================
    // SendVideoInit -- caches SPS/PPS for the SDP offer
    //
    // Never sent to the browser on its own. Every IDR carries its parameter sets
    // (repeatSPSPPS), and a frame without a picture makes Chrome ask for another
    // key frame and time the stream from it.
    // =========================================================================
    Result WebRTCServerTransportImpl::SendVideoInit(
        SessionHandle session, const char* codec, StreamID streamID, InitID initID,
        const NSize& streamResolution, const NRect& viewport, uint32_t bitDepth,
        bool stereoscopic, bool foveated, const void* initBlock, size_t initBlockSize)
    {
        const bool hevc = IsHevcCodec(codec ? codec : "H264");
        if (initBlock && initBlockSize > 0)
        {
            std::lock_guard<std::mutex> lock(m_videoInitMutex);
            m_videoInitBlock[hevc ? 1 : 0].assign(
                static_cast<const uint8_t*>(initBlock),
                static_cast<const uint8_t*>(initBlock) + initBlockSize);
            m_encoderIsHevc.store(hevc);
            m_videoInitId = initID;
        }
        if (streamResolution.width > 0 && streamResolution.height > 0)
        {
            m_streamResolution.width.store(streamResolution.width);
            m_streamResolution.height.store(streamResolution.height);
        }

        if (session != 0 && !GetSession(session))
            return Result::NOT_FOUND;

        // No OnReadyToReceiveVideo upcall: the caller holds the video adapter lock,
        // which the application takes after its own. OnSessionConnected raises it.
        (void)streamID;
        return Result::OK;
    }

    // =========================================================================
    // SendVideoFrame
    //
    // Routes pre-encoded H.264/HEVC NALUs from NVENC to the session's video
    // appsrc. GStreamer rtph264pay/rtph265pay handle:
    //   - Start code detection
    //   - FU-A fragmentation
    //   - RTP timestamp/sequence management
    //   - STAP-A aggregation
    //
    // TransmittableVideoFrame (from Video.h) is a class inheriting VideoFrame:
    //   - GetSubframeCount() -- number of NALUs
    //   - GetSubframeBuffer(idx, &bufPtr) -- get NBufferPtr for each NALU
    //   - GetSubframeType(idx) -- SubframeType (IDR, I, P, B, etc.)
    //   - GetPts() -- presentation timestamp
    //   - GetSequenceNumber() -- frame sequence number
    // =========================================================================
    Result WebRTCServerTransportImpl::SendVideoFrame(
        SessionHandle session, StreamID streamID,
        const TransmittableVideoFrame& frame)
    {
        if (!m_running.load())
            return Result::NOT_RUNNING;

        // Diagnostics: confirm the encoder->transport path is actually running.
        {
            static std::atomic<uint64_t> s_txVid{0};
            uint64_t n = s_txVid.fetch_add(1);
            if (n == 0 || (n % 120) == 0)
                NLog::Info(LOG_TAG, "Transport SendVideoFrame called x%llu (encoder output reaching transport)",
                           (unsigned long long)(n + 1));
        }

        const size_t subframeCount = frame.GetSubframeCount();
        if (subframeCount == 0)
            return Result::INVALID_ARG;

        // Determine if this is a key frame (any subframe is IDR)
        bool isKeyFrame = false;
        for (size_t i = 0; i < subframeCount; ++i)
        {
            if (frame.GetSubframeType(i) == VideoFrame::SubframeType::IDR)
            {
                isKeyFrame = true;
                break;
            }
        }

        int64_t pts = frame.GetPts();
        int64_t seqNum = frame.GetSequenceNumber();

        // Collect all subframe data into a contiguous buffer
        const uint8_t* frameData = nullptr;
        size_t frameSize = 0;

        if (subframeCount == 1)
        {
            // Single subframe -- zero-copy hot path
            NBufferPtr buf;
            if (!frame.GetSubframeBuffer(0, &buf) || !buf)
                return Result::INVALID_ARG;

            frameData = buf->GetNative();
            frameSize = buf->GetSize();
        }
        else
        {
            // Multiple subframes: concatenate into reusable buffer
            size_t totalSize = 0;
            for (size_t i = 0; i < subframeCount; ++i)
            {
                NBufferPtr buf;
                if (frame.GetSubframeBuffer(i, &buf) && buf)
                    totalSize += buf->GetSize();
            }

            if (totalSize == 0)
                return Result::INVALID_ARG;

            m_frameBuffer.resize(totalSize);
            size_t offset = 0;
            for (size_t i = 0; i < subframeCount; ++i)
            {
                NBufferPtr buf;
                if (frame.GetSubframeBuffer(i, &buf) && buf)
                {
                    std::memcpy(m_frameBuffer.data() + offset,
                                buf->GetNative(), buf->GetSize());
                    offset += buf->GetSize();
                }
            }
            frameData = m_frameBuffer.data();
            frameSize = totalSize;
        }

        if (!frameData || frameSize == 0)
            return Result::INVALID_ARG;

        // Sender-rate meter for ABR (once per encoded frame, not per session).
        if (m_abrEngine && seqNum != m_lastMeteredFrameSeq)
        {
            m_lastMeteredFrameSeq = seqNum;
            m_abrEngine->OnEncodedFrameProduced(frameSize);
        }

        // Route to session(s)
        uint64_t frameNumber = static_cast<uint64_t>(seqNum);
        const bool hevc = m_encoderIsHevc.load();
        if (session == 0)
        {
            // Broadcast to all connected sessions
            std::lock_guard<std::recursive_mutex> lock(m_sessionMutex);
            for (auto& [h, s] : m_sessions)
            {
                if (s && s->IsConnected() && s->CarriesHevc() == hevc)
                {
                    s->SendVideoFrame(frameData, frameSize, isKeyFrame, pts,
                                      frameNumber,
                                      m_streamResolution.width.load(),
                                      m_streamResolution.height.load());
                }
            }
        }
        else
        {
            auto s = GetSession(session);
            if (!s) return Result::NOT_FOUND;
            if (s->CarriesHevc() != hevc) return Result::OK;   // still switching
            s->SendVideoFrame(frameData, frameSize, isKeyFrame, pts,
                              frameNumber,
                              m_streamResolution.width.load(),
                              m_streamResolution.height.load());
        }

        return Result::OK;
    }

    // =========================================================================
    // SendAudioInit
    // =========================================================================
    Result WebRTCServerTransportImpl::SendAudioInit(
        SessionHandle session, const char* codec, StreamID streamID, InitID initID,
        uint32_t channels, uint32_t layout, NAudioFormat format, uint32_t samplingRate,
        const void* initBlock, size_t initBlockSize)
    {
        // Opus doesn't need an init block -- the codec params are in SDP.
        // Notify audio sender callback that we're ready.
        if (m_asCallback)
            m_asCallback->OnReadyToReceiveAudio(session, streamID, initID);

        return Result::OK;
    }

    // =========================================================================
    // SendAudioBuffer
    //
    // TransmittableAudioBuffer (from Audio.h) inherits AudioBuffer:
    //   - GetBuffer(&bufPtr) -- get the underlying NBufferPtr
    //   - GetPts() -- presentation timestamp
    //   - GetSequenceNumber() -- audio sequence number
    // =========================================================================
    Result WebRTCServerTransportImpl::SendAudioBuffer(
        SessionHandle session, StreamID streamID,
        const TransmittableAudioBuffer& buf)
    {
        if (!m_running.load())
            return Result::NOT_RUNNING;

        // Extract audio data from TransmittableAudioBuffer
        NBufferPtr audioBuf;
        if (!const_cast<TransmittableAudioBuffer&>(buf).GetBuffer(&audioBuf) || !audioBuf)
            return Result::INVALID_ARG;

        const uint8_t* audioData = audioBuf->GetNative();
        size_t audioSize = audioBuf->GetSize();
        int64_t pts = buf.GetPts();
        uint64_t seqNum = static_cast<uint64_t>(buf.GetSequenceNumber());

        if (!audioData || audioSize == 0)
            return Result::INVALID_ARG;

        if (session == 0)
        {
            std::lock_guard<std::recursive_mutex> lock(m_sessionMutex);
            for (auto& [h, s] : m_sessions)
            {
                if (s && s->IsConnected())
                    s->SendAudioBuffer(audioData, audioSize, pts, seqNum);
            }
        }
        else
        {
            auto s = GetSession(session);
            if (!s) return Result::NOT_FOUND;
            s->SendAudioBuffer(audioData, audioSize, pts, seqNum);
        }

        return Result::OK;
    }

    // =========================================================================
    // SendControllerEvent
    // =========================================================================
    Result WebRTCServerTransportImpl::SendControllerEvent(
        const char* controlID, const NCtlEvent* pEvent)
    {
        // Controller events are server->client (e.g., haptic feedback)
        // Serialize and send via service DataChannel
        (void)controlID; (void)pEvent;
        return Result::OK;
    }

    void WebRTCServerTransportImpl::SendGamepadRumble(
        const nsdk::ctls::svr::GamepadRumbleMessage& message)
    {
        if (const auto session = GetSession(static_cast<SessionHandle>(message.session)))
            session->SendGamepadRumble(message);
    }

    // =========================================================================
    // Cursor
    // =========================================================================
    // WebRTC clients get the cursor composited into the video (NvFBCCaptureWin
    // GPU pointer pass) and define no cursor message on the control channel.
    // MouseController polls every 1 ms and the Windows injector reports a change
    // on every poll, so sending here put ~1000 untagged messages/s on the control
    // channel under m_sessionMutex, which SendVideoFrame also takes. SetCursor
    // would also have serialized the Cursor object's heap pointers.
    Result WebRTCServerTransportImpl::SetCursor(const Cursor& /*cursor*/)
    {
        return Result::OK;
    }

    Result WebRTCServerTransportImpl::MoveCursor(float /*x*/, float /*y*/)
    {
        return Result::OK;
    }

    Result WebRTCServerTransportImpl::HideCursor()
    {
        return Result::OK;
    }

    // =========================================================================
    // SendApplicationMessage
    // =========================================================================
    Result WebRTCServerTransportImpl::SendApplicationMessage(
        SessionHandle session, const void* msg, size_t size)
    {
        if (session == 0)
        {
            std::lock_guard<std::recursive_mutex> lock(m_sessionMutex);
            for (auto& [h, s] : m_sessions)
            {
                if (s && s->IsConnected())
                    s->SendServiceMessage(msg, size);
            }
        }
        else
        {
            auto s = GetSession(session);
            if (!s) return Result::NOT_FOUND;
            s->SendServiceMessage(msg, size);
        }
        return Result::OK;
    }

    // =========================================================================
    // SetSessionSecurity -- DTLS-SRTP handles encryption in WebRTC
    // =========================================================================
    Result WebRTCServerTransportImpl::SetSessionSecurity(
        SessionHandle session, const char* cipherPassphrase)
    {
        // libdatachannel uses DTLS-SRTP by default. Additional app-layer
        // encryption can be layered on top if needed.
        (void)session; (void)cipherPassphrase;
        return Result::OK;
    }

    // =========================================================================
    // Resize
    // =========================================================================
    Result WebRTCServerTransportImpl::ResizeVideoStreamStatic(
        StreamID streamID, int32_t width, int32_t height)
    {
        m_streamResolution.width.store(width);
        m_streamResolution.height.store(height);
        NLog::Info(LOG_TAG, "Static resize: %dx%d", width, height);
        return Result::OK;
    }

    Result WebRTCServerTransportImpl::ResizeVideoStreamDynamic(
        SessionHandle session, StreamID streamID, int32_t width, int32_t height)
    {
        m_streamResolution.width.store(width);
        m_streamResolution.height.store(height);
        NLog::Info(LOG_TAG, "Dynamic resize: %dx%d (session %lld)",
                   width, height, (long long)session);
        return Result::OK;
    }

    // =========================================================================
    // StreamVideoCudaBuffer -- not supported in libdatachannel path
    // (requires external NVENC encode first, then SendVideoFrame)
    // =========================================================================
    Result WebRTCServerTransportImpl::StreamVideoCudaBuffer(
        void* cudaBuffer, size_t pitchBytes,
        int32_t width, int32_t height,
        CudaBufferFormat format, SessionHandle session, StreamID streamID)
    {
        (void)cudaBuffer; (void)pitchBytes; (void)width; (void)height;
        (void)format; (void)session; (void)streamID;
        return Result::NOT_SUPPORTED;
    }

    // =========================================================================
    // Callbacks from sessions
    // =========================================================================
    void WebRTCServerTransportImpl::OnSessionConnected(
        SessionHandle handle, const std::string& clientID)
    {
        NLog::Info(LOG_TAG, "Session %lld connected (client=%s)",
                   (long long)handle, clientID.c_str());

        // Track primary session for ABR reconfigure routing
        m_primarySessionHandle.store(handle);

        // Before OnVideoStreamSubscribed, which resumes encoding. The encoder is
        // shared, so a session joining another viewer keeps the current target.
        const auto session = GetSession(handle);
        bool otherViewer = false;
        {
            std::lock_guard<std::recursive_mutex> lock(m_sessionMutex);
            for (const auto& [h, s] : m_sessions)
                otherViewer = otherViewer || (h != handle && s && s->IsConnected());
        }
        if (session && !otherViewer && m_abrEngine)
            m_abrEngine->StartWebRTCEstimate(session->StartBitrateBps());

        if (m_cmCallback)
            m_cmCallback->OnClientSubscribed(handle);

        if (m_vsCallback)
            m_vsCallback->OnVideoStreamSubscribed(handle, DEFAULT_STREAM);

        if (m_asCallback)
            m_asCallback->OnAudioStreamSubscribed(handle, DEFAULT_STREAM);

        // The first frame a browser decodes must be an IDR, and with an infinite
        // GOP the encoder only makes one when asked (AMD AVStreamer::
        // OnReadyToReceiveVideo, Sunshine idr_events).
        InitID videoInitId = INVALID_INIT_ID;
        {
            std::lock_guard<std::mutex> lock(m_videoInitMutex);
            videoInitId = m_videoInitId;
        }
        if (m_vsCallback)
        {
            m_vsCallback->OnReadyToReceiveVideo(handle, DEFAULT_STREAM, videoInitId);
            NLog::Info(LOG_TAG, "Session %lld: OnReadyToReceiveVideo fired (initID=%lld) — IDR forced (Sunshine idr_events 1:1)",
                       (long long)handle, (long long)videoInitId);
        }
    }

    void WebRTCServerTransportImpl::OnSessionDisconnected(
        SessionHandle handle,
        ServerTransport::ConnectionManagerCallback::DisconnectReason reason)
    {
        NLog::Info(LOG_TAG, "Session %lld disconnected (reason=%d)",
                   (long long)handle, (int)reason);

        // A peer-state transition can happen before Close() reaches the input
        // channel. Releasing here makes disconnect, timeout, replacement, and
        // explicit close converge on the same idempotent lease teardown.
        ReleaseGamepadLeases(handle);

        auto session = GetSession(handle);
        if (m_cmCallback && session && session->TryMarkDisconnectNotified())
            m_cmCallback->OnClientDisconnected(handle, reason);

        // Remove session
        {
            std::lock_guard<std::recursive_mutex> lock(m_sessionMutex);
            m_sessions.erase(handle);
        }

        // Nothing else closes the pipeline until the WebSocket goes away, and it
        // holds media ports. This may be a GStreamer thread, so hand it off.
        if (session && m_signalingHandler)
            m_signalingHandler->RequestTeardown(session);

        // Exit after disconnect (NVCF single-session pattern)
        if (m_params.GetExitAfterDisconnect() && GetActiveConnectionCount() == 0)
        {
            NLog::Info(LOG_TAG, "No active sessions, exit-after-disconnect enabled");
            // Application should handle this via the disconnect callback
        }
    }

    void WebRTCServerTransportImpl::OnInputEvent(
        SessionHandle handle, const std::string& controlID, const NCtlEvent& event)
    {
        if (m_icCallback)
            m_icCallback->OnControllerInputEvent(handle, controlID.c_str(), event);
    }

    nsdk::ctls::svr::ControllerAttachmentResponse
    WebRTCServerTransportImpl::AttachGamepad(
        SessionHandle handle,
        const nsdk::ctls::svr::ControllerAttachmentRequest& request)
    {
        if (m_icCallback)
            return m_icCallback->AttachGamepad(handle, request);

        nsdk::ctls::svr::ControllerAttachmentResponse response;
        response.slot = request.requestedSlot;
        response.sequence = request.sequence;
        response.result =
            nsdk::ctls::ControllerAttachmentResult::REJECTED_PROVIDER_UNAVAILABLE;
        return response;
    }

    bool WebRTCServerTransportImpl::DetachGamepad(
        SessionHandle handle,
        uint8_t slot,
        uint32_t generation,
        uint32_t sequence,
        bool legacy)
    {
        return m_icCallback &&
               m_icCallback->DetachGamepad(
                   handle, slot, generation, sequence, legacy);
    }

    nsdk::ctls::svr::ControllerAttachmentResponse
    WebRTCServerTransportImpl::KeepGamepadLeaseAlive(
        SessionHandle handle,
        uint8_t slot,
        uint32_t generation,
        uint32_t sequence)
    {
        if (m_icCallback)
        {
            return m_icCallback->KeepGamepadLeaseAlive(
                handle, slot, generation, sequence);
        }

        nsdk::ctls::svr::ControllerAttachmentResponse response;
        response.slot = slot;
        response.sequence = sequence;
        response.result = nsdk::ctls::ControllerAttachmentResult::REJECTED_SESSION;
        return response;
    }

    bool WebRTCServerTransportImpl::DispatchGamepadInput(
        SessionHandle handle,
        uint8_t slot,
        uint32_t generation,
        uint32_t sequence,
        bool legacy,
        const char* eventID,
        const NCtlEvent& event)
    {
        return m_icCallback &&
               m_icCallback->DispatchGamepadInput(
                   handle, slot, generation, sequence, legacy, eventID, event);
    }

    bool WebRTCServerTransportImpl::DispatchGamepadAnalog(
        SessionHandle handle,
        uint8_t slot,
        uint32_t generation,
        uint32_t sequence,
        const nsdk::ctls::svr::GamepadAnalogState& state)
    {
        return m_icCallback &&
               m_icCallback->DispatchGamepadAnalog(
                   handle, slot, generation, sequence, state);
    }

    void WebRTCServerTransportImpl::ReleaseGamepadLeases(SessionHandle handle)
    {
        if (m_icCallback)
            m_icCallback->ReleaseGamepadLeases(handle);
    }

    void WebRTCServerTransportImpl::OnServiceMessage(
        SessionHandle handle, const void* data, size_t size)
    {
        if (m_appCallback)
            m_appCallback->OnAppMessage(handle, data, size);
    }

    bool WebRTCServerTransportImpl::RequestFramerateChange(
        SessionHandle handle, uint32_t fps, uint32_t sequence)
    {
        if (!m_vsCallback)
            return false;

        // The application stops its capture thread before the transport shuts
        // down (ServerApp::Terminate), so a queued reply cannot outlive `this`.
        return m_vsCallback->OnFramerateSwitchRequest(
            handle, DEFAULT_STREAM, fps, sequence,
            [this, handle](const FramerateSwitchState& state) {
                if (auto session = GetSession(handle))
                    session->SendFramerateState(state);
            });
    }

    bool WebRTCServerTransportImpl::GetFramerateState(FramerateSwitchState& state) const
    {
        return m_vsCallback && m_vsCallback->GetFramerateSwitchState(DEFAULT_STREAM, state);
    }

    bool WebRTCServerTransportImpl::RequestResolutionChange(
        SessionHandle handle, uint8_t code, uint32_t sequence)
    {
        if (!m_vsCallback)
            return false;

        return m_vsCallback->OnResolutionSwitchRequest(
            handle, DEFAULT_STREAM, code, sequence,
            [this, handle](const ResolutionSwitchState& state) {
                if (auto session = GetSession(handle))
                {
                    session->SendResolutionState(state);
                    session->PushFramerateState();
                }
            });
    }

    bool WebRTCServerTransportImpl::RequestVideoMode(
        SessionHandle handle, uint32_t width, uint32_t height, uint32_t sequence)
    {
        if (!m_vsCallback)
            return false;

        return m_vsCallback->OnVideoModeRequest(
            handle, DEFAULT_STREAM, width, height, sequence,
            [this, handle](const VideoModeState& state) {
                if (auto session = GetSession(handle))
                {
                    session->SendVideoModeState(state);
                    session->PushFramerateState();
                }
            });
    }

    bool WebRTCServerTransportImpl::GetVideoModeState(VideoModeState& state) const
    {
        return m_vsCallback && m_vsCallback->GetVideoModeState(DEFAULT_STREAM, state);
    }

    std::vector<VideoModeInfo> WebRTCServerTransportImpl::GetVideoModes() const
    {
        return m_vsCallback ? m_vsCallback->GetVideoModes(DEFAULT_STREAM) : std::vector<VideoModeInfo>{};
    }

    void WebRTCServerTransportImpl::SetBitrateLimit(int64_t limitBps)
    {
        if (m_abrEngine)
            m_abrEngine->SetSessionBitrateLimit(limitBps);
    }

    int64_t WebRTCServerTransportImpl::GetEncoderBitrate() const
    {
        return m_abrEngine ? m_abrEngine->GetCurrentBitrate() : 0;
    }

    bool WebRTCServerTransportImpl::GetResolutionState(ResolutionSwitchState& state) const
    {
        return m_vsCallback && m_vsCallback->GetResolutionSwitchState(DEFAULT_STREAM, state);
    }

    void WebRTCServerTransportImpl::OnVideoSubscribed(
        SessionHandle handle, StreamID streamID)
    {
        if (m_vsCallback)
            m_vsCallback->OnVideoStreamSubscribed(handle, streamID);
    }

    void WebRTCServerTransportImpl::OnAudioSubscribed(
        SessionHandle handle, StreamID streamID)
    {
        if (m_asCallback)
            m_asCallback->OnAudioStreamSubscribed(handle, streamID);
    }

    void WebRTCServerTransportImpl::OnVideoStats(
        SessionHandle handle, StreamID streamID,
        const ServerTransport::VideoStatsCallback::Stats& stats)
    {
        if (m_statsCallback)
            m_statsCallback->OnVideoStats(handle, streamID, stats);
    }

    // =========================================================================
    // RequestKeyFrame -- Sunshine IDX_REQUEST_IDR_FRAME 1:1
    //
    // Sunshine (src/stream.cpp): the client control packet IDX_REQUEST_IDR_FRAME
    // raises session->video.idr_events; the encode_run loop pops it and calls
    // session->request_idr_frame(), which sets force_idr=true on the next
    // nvenc->encode_frame(frame_index, force_idr). After that frame, force_idr
    // is reset to false (request_normal_frame()).
    //
    // Our 1:1 mapping: the browser's RTCP PLI/FIR -> webrtcbin "GstForceKeyUnit"
    // upstream event -> session pad probe -> RequestKeyFrame() -> the video
    // sender callback's OnForceUpdateRequest(streamID) -> AVStreamer forwards to
    // MonoscopicVideoOutput::ForceKeyFrame() which ORs NV_ENC_PIC_FLAG_FORCEIDR
    // into the next SubmitCapturedFrame (single-shot, auto-cleared) -- exactly
    // Sunshine's force_idr one-shot semantics.
    void WebRTCServerTransportImpl::RequestKeyFrame(SessionHandle handle, StreamID streamID)
    {
        // ── PLI/FIR handling — adaptive bootstrap vs steady-state ────────────
        // VERIFIED root cause of "connects but stays black" (live gs-test logs,
        // 2026-06-22): the browser repeatedly emits PLI for sessions 9/10 and
        // never decodes a keyframe. At the locked 25 Mbps CBR an IDR is ~200 KB
        // (~140 RTP packets); a single lost packet makes it undecodable, so the
        // browser PLIs. With a flat 3 s suppression the next IDR arrives up to
        // 3 s later — and if it is also lossy the screen stays black for many
        // seconds. Sunshine/GFN instead recover the FIRST keyframe quickly.
        //
        // Fix: two-phase rate limit, per session:
        //   • Bootstrap window (first kBootstrapWindow after the session's first
        //     keyframe request): honour PLI every kFastInterval (≈600 ms) so the
        //     browser reliably obtains a decodable keyframe right after connect.
        //   • Steady-state: fall back to the kSteadyInterval (3 s) anti-IDR-storm
        //     safety valve (NVENC steering Rule #1/#8 — Intra Refresh handles
        //     ongoing recovery between IDRs at 25 Mbps).
        // This is NOT "honour every PLI": the bootstrap cap (≈600 ms) still
        // prevents a 60 Hz IDR storm while making session start robust to loss.
        static std::mutex s_idrMtx;
        struct IdrState {
            std::chrono::steady_clock::time_point firstReq{};
            std::chrono::steady_clock::time_point lastIdr{};
            bool seen = false;
        };
        static std::map<SessionHandle, IdrState> s_idr;
        // Intra refresh is off by default (Defines.h enableIntraRefresh) and the
        // GOP is infinite, so a PLI is the only recovery for a loss NACK cannot
        // repair: a 3 s steady cap froze the picture for up to 3 s. A one-frame
        // VBV with lowDelayKeyFrameScale=1 keeps each IDR near one frame's size.
        static const auto kFastInterval = [] {
            const char* v = std::getenv("NIMBUS_KEYFRAME_MIN_MS");
            const int ms = v ? std::atoi(v) : 0;
            return std::chrono::milliseconds(ms >= 50 && ms <= 5000 ? ms : 600);
        }();
        const auto kSteadyInterval       = kFastInterval;
        constexpr auto kBootstrapWindow  = std::chrono::seconds(8);
        const auto now = std::chrono::steady_clock::now();
        bool bootstrap = false;
        {
            std::lock_guard<std::mutex> lk(s_idrMtx);
            auto& st = s_idr[handle];
            if (!st.seen) { st.seen = true; st.firstReq = now; }
            bootstrap = (now - st.firstReq) < kBootstrapWindow;
            const auto minInterval = bootstrap ? kFastInterval : kSteadyInterval;
            if (st.lastIdr.time_since_epoch().count() != 0 &&
                (now - st.lastIdr) < minInterval)
            {
                // Suppress — Intra Refresh covers recovery between IDRs.
                return;
            }
            st.lastIdr = now;
        }

        NLog::Info(LOG_TAG, "Session %lld: keyframe requested (PLI/FIR -> ForceKeyFrame, %s), stream %u",
                   (long long)handle, bootstrap ? "bootstrap 600ms" : "steady 600ms",
                   (unsigned)streamID);
        if (m_vsCallback)
            m_vsCallback->OnForceUpdateRequest(streamID);
    }

    // =========================================================================
    // RequestBitrateChange -- rtpgccbwe direct-estimate path
    //
    // rtpgccbwe emits the complete GCC estimate through estimated-bitrate.
    // Apply that estimate once, constrained only by NimbusPlay's configured
    // product floor and session ceiling. The resulting callback ultimately
    // calls NvEncReconfigureEncoder without forceIDR / resetEncoder.
    //
    // Verified sources (no guessing):
    //   - rtpgccbwe docs (gstreamer.freedesktop.org/documentation/rsrtp/
    //     rtpgccbwe.html): "User should connect to the
    //     rtpgccbwe::notify::estimated-bitrate signal to make the encoders
    //     target that new estimated bitrate"
    //   - NVENC PG §8.4 dynamic reconfigure (bitrate change is sync, no IDR)
    //
    // streamID parameter follows the established RequestKeyFrame() pattern.
    // =========================================================================
    void WebRTCServerTransportImpl::RequestBitrateChange(SessionHandle handle,
                                                         int64_t bitrate,
                                                         StreamID streamID)
    {
        if (bitrate <= 0)
            return;

        if (m_abrEngine)
        {
            m_abrEngine->ApplyWebRTCEstimatedBitrate(bitrate);
        }
        else if (m_vsCallback)
        {
            const int64_t maxBitrate = std::max(
                kWebRTCProductMinBitrateBps,
                static_cast<int64_t>(m_params.GetTargetBitrate()
                    ? m_params.GetTargetBitrate()
                    : kWebRTCDefaultTargetBitrateBps));
            const int64_t appliedBitrate = std::max(
                kWebRTCProductMinBitrateBps,
                std::min(bitrate, maxBitrate));
            NLog::Info(LOG_TAG,
                "WebRTC rtpgccbwe estimated-bitrate=%lld bps, encoder-target=%lld bps",
                (long long)bitrate, (long long)appliedBitrate);
            m_vsCallback->OnBitrateChangeReceiverRequest(
                handle, streamID, appliedBitrate);
        }
    }

    // =========================================================================
    // PushRawAudioToSessions
    // =========================================================================
    void WebRTCServerTransportImpl::PushRawAudioToSessions(
        const int16_t* pcmData, size_t sampleCount,
        uint32_t sampleRate, uint32_t channels)
    {
        std::lock_guard<std::recursive_mutex> lock(m_sessionMutex);
        for (auto& [h, s] : m_sessions)
        {
            if (s && s->IsConnected())
                s->PushAudioPCM(pcmData, sampleCount, sampleRate, channels, 0);
        }
    }

    void WebRTCServerTransportImpl::PushRawAudioToSessionsFloat(
        const float* pcmFloat, size_t sampleCount,
        uint32_t sampleRate, uint32_t channels)
    {
        // Convert float to int16
        std::vector<int16_t> pcm16(sampleCount);
        for (size_t i = 0; i < sampleCount; ++i)
        {
            float sample = pcmFloat[i];
            if (sample > 1.0f) sample = 1.0f;
            if (sample < -1.0f) sample = -1.0f;
            pcm16[i] = static_cast<int16_t>(sample * 32767.0f);
        }
        PushRawAudioToSessions(pcm16.data(), sampleCount, sampleRate, channels);
    }

    std::string WebRTCServerTransportImpl::GetGameClientID() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_sessionMutex);
        for (const auto& [handle, session] : m_sessions)
            if (session && session->IsConnected() && session->IsForGame()) return session->GetClientID();
        return {};
    }

    // =========================================================================
    // BroadcastControlMessage
    // =========================================================================
    void WebRTCServerTransportImpl::BroadcastControlMessage(
        const uint8_t* data, size_t size)
    {
        std::lock_guard<std::recursive_mutex> lock(m_sessionMutex);
        for (auto& [h, s] : m_sessions)
        {
            if (s && s->IsConnected())
                s->SendServiceMessage(data, size);
        }
    }

} // namespace nsdk::transport_webrtc

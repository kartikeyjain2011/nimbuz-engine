/*
 * NimbusStream SDK -- Stream ticket authentication
 *
 * Verifies the short-lived, session-scoped ticket the control plane hands the
 * browser before it connects to a worker's signaling endpoint.
 *
 * WHY THIS EXISTS
 * The worker's signaling port is reachable by anything that can route to the
 * VM. Without this check, possession of the URL is the only thing standing
 * between an arbitrary client and an SDP offer for someone else's session —
 * the control plane was already minting a ticket, but nothing verified it.
 *
 * The formats and their rules are in StreamPass.h.
 *
 * The secret is the shared streaming secret delivered to the VM out of band
 * (session.env / STREAM_TICKET_SECRET). When no secret is configured the
 * verifier reports Disabled, and the caller decides whether that is acceptable
 * — it is only acceptable for local development.
 *
 * Namespace: nsdk::transport_webrtc
 * MIT License -- Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "StreamPass.h"

#include <string>

namespace nsdk::transport_webrtc
{
    const char* TicketResultToString(TicketResult r) noexcept;

    class StreamTicketVerifier
    {
    public:
        // `secret` empty -> verification disabled. `expectedSessionId` empty ->
        // signature and expiry are still enforced, session binding is not. The
        // same goes for `vm`, the name a pass must have been issued for.
        void Configure(const std::string& secret, const std::string& expectedSessionId, const std::string& vm);

        bool IsEnabled() const noexcept { return !m_secret.empty(); }

        // `pass` receives what a valid pass says and is cleared otherwise.
        TicketResult Verify(const std::string& token, StreamPass& pass) const;

        // Pull `token` out of an HTTP request line ("GET /ws?token=... HTTP/1.1").
        static std::string ExtractTokenFromRequest(const std::string& request);

        // Path portion of the request line, without query string.
        static std::string ExtractPathFromRequest(const std::string& request);

    private:
        std::string m_secret;
        std::string m_expectedSessionId;
        std::string m_vm;
    };

} // namespace nsdk::transport_webrtc

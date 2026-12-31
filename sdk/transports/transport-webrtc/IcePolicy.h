/*
 * NimbusStream SDK — ICE Transport Policy (NAT-type → STUN/TURN decision)
 *
 * Encodes the NAT-traversal decision matrix documented by NVIDIA's VIOS
 * (Video IO & Storage) "Remote Access Options / Installation of STUN / TURN
 * Server" section. It answers one question: given the NAT types of the two
 * peers, is a TURN relay MANDATORY, or will STUN (direct/hole-punched) work?
 *
 * NVIDIA VIOS matrix (paraphrased for compliance):
 *   Symmetric  ↔ Symmetric              → TURN required
 *   Symmetric  ↔ Port-Restricted Cone   → TURN required
 *   Symmetric  ↔ Address-Restricted Cone→ STUN (works, but unreliable)
 *   Symmetric  ↔ Full Cone              → STUN
 *   everything else                     → STUN
 *
 * The controlling insight (RFC 4787 / RFC 5128): a Symmetric NAT allocates a
 * NEW external port per destination, so a remote peer behind a
 * port-restricted (or another symmetric) NAT can never predict/reach it —
 * hole punching fails and a relay is the only path. All cone-type combinations
 * can be traversed with STUN-discovered server-reflexive candidates.
 *
 * Cloud-gaming application (validates the STUNner TURN plan): the GPU worker
 * VM's NAT type is typically known/fixed (cloud NAT ≈ port-restricted or
 * address-restricted); the browser client's NAT type is unknown until ICE.
 * We therefore mint per-session TURN credentials proactively but keep the ICE
 * transport policy at "all" so direct candidates win when possible and the
 * relay is used only as fallback — unless a known Symmetric↔Symmetric or
 * Symmetric↔Port-Restricted pairing forces "relay".
 *
 * Namespace: nsdk::transport_webrtc
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <string>

namespace nsdk::transport_webrtc
{
    // ─────────────────────────────────────────────────────────────────────────
    // NatType — RFC 3489/4787 NAT behavior classification (STUN-discoverable).
    // ─────────────────────────────────────────────────────────────────────────
    enum class NatType
    {
        UNKNOWN = 0,        // Not yet probed — assume the safe (relay-capable) path
        OPEN,               // No NAT / public address (host candidate reachable)
        FULL_CONE,          // Any external host can send to the mapped port
        ADDRESS_RESTRICTED, // Only hosts we've sent to (any port) can reply
        PORT_RESTRICTED,    // Only hosts:ports we've sent to can reply
        SYMMETRIC,          // New mapping per destination — unpredictable externally
        BLOCKED             // UDP blocked entirely (TURN/TCP or TURN/TLS only)
    };

    // ─────────────────────────────────────────────────────────────────────────
    // IceTransportPolicy — mirrors the W3C RTCIceTransportPolicy values used by
    // webrtcbin (and libdatachannel rtcTransportPolicy). "all" tries host/srflx
    // then relay; "relay" forces the TURN relay only.
    // ─────────────────────────────────────────────────────────────────────────
    enum class IceTransportPolicy
    {
        ALL,        // Direct (host + server-reflexive) preferred, relay as fallback
        RELAY       // Force TURN relay only (no direct candidates emitted)
    };

    // ─────────────────────────────────────────────────────────────────────────
    // IceDecision — the outcome of evaluating a peer NAT pairing.
    // ─────────────────────────────────────────────────────────────────────────
    struct IceDecision
    {
        bool               turnRequired;   // true → a relay is mandatory for connectivity
        bool               turnReliable;   // false → STUN may work but is unreliable (provision TURN)
        IceTransportPolicy policy;         // recommended ICE transport policy
        const char*        rationale;      // human-readable reason (for logs/telemetry)
    };

    // ─────────────────────────────────────────────────────────────────────────
    // IcePolicy — pure decision logic (no I/O, no state).
    // ─────────────────────────────────────────────────────────────────────────
    class IcePolicy
    {
    public:
        /// Evaluate the VIOS NAT-type matrix for a worker↔client pairing.
        ///
        /// Returns turnRequired=true for the two pairings VIOS marks TURN-only
        /// (Symmetric↔Symmetric, Symmetric↔Port-Restricted). The
        /// Symmetric↔Address-Restricted case is flagged turnReliable=false
        /// (STUN "works but probably not reliable" per VIOS) so callers can
        /// still provision a relay. All remaining combinations resolve to STUN
        /// with policy=ALL.
        ///
        /// The evaluation is symmetric in its arguments (order does not matter).
        static IceDecision Evaluate(NatType a, NatType b) noexcept
        {
            // UDP fully blocked on either side → relay is the only option.
            if (a == NatType::BLOCKED || b == NatType::BLOCKED)
            {
                return { true, true, IceTransportPolicy::RELAY,
                         "UDP blocked on a peer — TURN relay mandatory" };
            }

            const bool aSym = (a == NatType::SYMMETRIC);
            const bool bSym = (b == NatType::SYMMETRIC);

            // Symmetric ↔ Symmetric → TURN required (neither side is predictable).
            if (aSym && bSym)
            {
                return { true, true, IceTransportPolicy::RELAY,
                         "Symmetric↔Symmetric — hole punching impossible, TURN required" };
            }

            // Symmetric ↔ Port-Restricted → TURN required.
            if ((aSym && b == NatType::PORT_RESTRICTED) ||
                (bSym && a == NatType::PORT_RESTRICTED))
            {
                return { true, true, IceTransportPolicy::RELAY,
                         "Symmetric↔Port-Restricted — TURN required" };
            }

            // Symmetric ↔ Address-Restricted → STUN may work but is unreliable.
            if ((aSym && b == NatType::ADDRESS_RESTRICTED) ||
                (bSym && a == NatType::ADDRESS_RESTRICTED))
            {
                return { false, false, IceTransportPolicy::ALL,
                         "Symmetric↔Address-Restricted — STUN unreliable, provision TURN fallback" };
            }

            // Everything else (any cone combination, OPEN, unknown-with-cone) → STUN.
            return { false, true, IceTransportPolicy::ALL,
                     "Cone/open NAT pairing — STUN direct connectivity expected" };
        }

        /// Conservative default when a peer's NAT type is not yet known.
        /// Cloud workers should still provision TURN so the fallback exists the
        /// moment ICE reveals a restrictive client. policy stays ALL so a direct
        /// path wins whenever it is available.
        static IceDecision DefaultProvisionTurn() noexcept
        {
            return { false, true, IceTransportPolicy::ALL,
                     "NAT type unknown — keep ALL, provision TURN as fallback" };
        }

        /// Map the policy enum to the string webrtcbin / NVCF ApplyStreamingCreds
        /// expect ("all" | "relay"). Matches WebRTCServerTransportImpl's
        /// iceTransportPolicy argument.
        static const char* PolicyToString(IceTransportPolicy p) noexcept
        {
            return (p == IceTransportPolicy::RELAY) ? "relay" : "all";
        }

        /// Parse a STUN-probe/classifier string into a NatType. Accepts the
        /// common labels emitted by STUN NAT-behavior discovery (RFC 5780).
        static NatType ParseNatType(const std::string& s) noexcept
        {
            if (s == "open" || s == "none")            return NatType::OPEN;
            if (s == "full-cone" || s == "fullcone")   return NatType::FULL_CONE;
            if (s == "address-restricted" ||
                s == "addr-restricted")                return NatType::ADDRESS_RESTRICTED;
            if (s == "port-restricted")                return NatType::PORT_RESTRICTED;
            if (s == "symmetric")                      return NatType::SYMMETRIC;
            if (s == "blocked" || s == "udp-blocked")  return NatType::BLOCKED;
            return NatType::UNKNOWN;
        }
    };

} // namespace nsdk::transport_webrtc

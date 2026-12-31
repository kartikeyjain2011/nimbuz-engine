// What a session pass says, once its signature is known to be good. Two issuers
// share one secret:
//
//   api-gateway      base64url("<sessionId>.<unix expiry>") "." base64url(HMAC(the text before encoding))
//   website backend  base64url({"sid","uid","vm","res","fps","exp"}) "." base64url(HMAC(the encoded text))
//
// A pass of one kind can never be read as the other: the signed text of the first
// always contains a dot, that of the second never does.
//
// Header-only; the caller provides HMAC-SHA256.
// MIT License - Copyright (c) 2025 NimbusPlay
#pragma once

#include "WebAppProtocol.h"

#include <cstdint>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

namespace nsdk::transport_webrtc
{
    enum class TicketResult
    {
        Valid,
        Disabled,        // no secret configured (development only)
        Missing,         // no token presented
        Malformed,
        BadSignature,
        Expired,
        SessionMismatch, // issued for another session or another VM
    };

    struct StreamPass
    {
        std::string     sessionId;
        std::string     vm;     // empty when the issuer does not say
        webapp::Picture limit;  // what the player's plan allows; zeros when not stated
        bool            fromWebsite = false;
    };

    struct PassRules
    {
        std::string sessionId;  // empty = any session
        std::string vm;         // empty = any VM
        int64_t     nowSeconds = 0;
        // True when `signature` is the HMAC-SHA256 of `text`, compared in constant time.
        std::function<bool(const std::string& text, const std::string& signature)> isSignatureOf;
    };

    inline bool Base64UrlDecode(const std::string& in, std::string& out)
    {
        out.clear();
        uint32_t buffer = 0;
        int bits = 0;
        for (const char c : in)
        {
            int value = -1;
            if (c >= 'A' && c <= 'Z') value = c - 'A';
            else if (c >= 'a' && c <= 'z') value = c - 'a' + 26;
            else if (c >= '0' && c <= '9') value = c - '0' + 52;
            else if (c == '-') value = 62;
            else if (c == '_') value = 63;
            if (value < 0) return false;
            buffer = (buffer << 6) | static_cast<uint32_t>(value);
            bits += 6;
            if (bits >= 8)
            {
                bits -= 8;
                out.push_back(static_cast<char>((buffer >> bits) & 0xFF));
            }
        }
        return true;
    }

    inline TicketResult ReadPass(const std::string& token, const PassRules& rules, StreamPass& pass)
    {
        pass = {};
        if (token.empty()) return TicketResult::Missing;

        const size_t dot = token.find('.');
        if (dot == std::string::npos || dot == 0 || dot + 1 >= token.size()) return TicketResult::Malformed;
        const std::string encoded = token.substr(0, dot);
        std::string payload, signature;
        if (!Base64UrlDecode(encoded, payload) || payload.empty() ||
            !Base64UrlDecode(token.substr(dot + 1), signature) || signature.size() != 32)
            return TicketResult::Malformed;

        // Nothing in the payload is believed before this passes.
        const bool fromWebsite = payload.front() == '{';
        if (!rules.isSignatureOf(fromWebsite ? encoded : payload, signature)) return TicketResult::BadSignature;

        int64_t expiry = 0;
        if (fromWebsite)
        {
            pass.fromWebsite = true;
            pass.sessionId = webapp::JsonText(payload, "sid");
            pass.vm = webapp::JsonText(payload, "vm");
            pass.limit = webapp::ParsePicture(webapp::JsonText(payload, "res"),
                                              webapp::JsonNumber(payload, "fps").value_or(0.0));
            expiry = static_cast<int64_t>(webapp::JsonNumber(payload, "exp").value_or(0.0));
        }
        else
        {
            // The session id may itself contain dots.
            const size_t last = payload.rfind('.');
            if (last == std::string::npos || last == 0) return TicketResult::Malformed;
            pass.sessionId = payload.substr(0, last);
            expiry = std::strtoll(payload.c_str() + last + 1, nullptr, 10);
        }

        TicketResult result = TicketResult::Valid;
        if (pass.sessionId.empty() || expiry <= 0) result = TicketResult::Malformed;
        else if (rules.nowSeconds > expiry) result = TicketResult::Expired;
        else if ((!rules.sessionId.empty() && pass.sessionId != rules.sessionId) ||
                 (!rules.vm.empty() && !pass.vm.empty() && pass.vm != rules.vm))
            result = TicketResult::SessionMismatch;
        if (result != TicketResult::Valid) pass = {};
        return result;
    }
}

/*
 * NimbusStream SDK -- Stream ticket authentication (implementation)
 *
 * Crypto follows the same portability split the WebSocket handshake already
 * uses in this transport: OpenSSL on Linux/macOS, native CNG (bcrypt) on
 * Windows, so the MSVC/GStreamer build needs no OpenSSL link.
 *
 * MIT License -- Copyright (c) 2025 NimbusPlay
 */

#include "StreamTicketAuth.h"
#include "../transport-nimbus/NLog.h"

#include <chrono>
#include <cstring>
#include <vector>

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
    #include <bcrypt.h>
    #pragma comment(lib, "bcrypt.lib")
#else
    #include <openssl/evp.h>
    #include <openssl/hmac.h>
    #include <openssl/sha.h>
#endif

namespace
{
    constexpr const char* LOG_TAG = "StreamTicket";
    constexpr size_t HMAC_SHA256_LEN = 32;

    /** HMAC-SHA256 over `data` with `key`. Returns false if the platform API fails. */
    bool HmacSha256(const std::string& key, const std::string& data,
                    uint8_t out[HMAC_SHA256_LEN])
    {
#ifdef _WIN32
        // BCRYPT_HMAC_SHA256_ALG_HANDLE is a pseudo-handle usable directly with
        // BCryptHash when a key is supplied (MS Learn: BCryptHash).
        NTSTATUS st = BCryptHash(
            BCRYPT_HMAC_SHA256_ALG_HANDLE,
            reinterpret_cast<PUCHAR>(const_cast<char*>(key.data())),
            static_cast<ULONG>(key.size()),
            reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())),
            static_cast<ULONG>(data.size()),
            out, static_cast<ULONG>(HMAC_SHA256_LEN));
        return st == 0; // STATUS_SUCCESS
#else
        unsigned int len = 0;
        const unsigned char* res = ::HMAC(
            EVP_sha256(),
            key.data(), static_cast<int>(key.size()),
            reinterpret_cast<const unsigned char*>(data.data()), data.size(),
            out, &len);
        return res != nullptr && len == HMAC_SHA256_LEN;
#endif
    }

    /**
     * Length-independent, content-constant-time comparison.
     * A byte-by-byte early return would leak the expected signature one byte at
     * a time to an attacker who can measure response timing.
     */
    bool ConstantTimeEqual(const uint8_t* a, const uint8_t* b, size_t len)
    {
        uint8_t diff = 0;
        for (size_t i = 0; i < len; ++i)
            diff |= static_cast<uint8_t>(a[i] ^ b[i]);
        return diff == 0;
    }
}

namespace nsdk::transport_webrtc
{
    const char* TicketResultToString(TicketResult r) noexcept
    {
        switch (r)
        {
        case TicketResult::Valid:           return "valid";
        case TicketResult::Disabled:        return "disabled";
        case TicketResult::Missing:         return "missing";
        case TicketResult::Malformed:       return "malformed";
        case TicketResult::BadSignature:    return "bad_signature";
        case TicketResult::Expired:         return "expired";
        case TicketResult::SessionMismatch: return "session_mismatch";
        }
        return "unknown";
    }

    void StreamTicketVerifier::Configure(const std::string& secret,
                                         const std::string& expectedSessionId, const std::string& vm)
    {
        m_secret            = secret;
        m_expectedSessionId = expectedSessionId;
        m_vm                = vm;

        if (m_secret.empty())
        {
            NLog::Warning(LOG_TAG,
                "No ticket secret configured -- signaling accepts UNAUTHENTICATED "
                "clients. This is for local development only.");
        }
        else
        {
            NLog::Info(LOG_TAG, "Ticket verification enabled (session=%s, vm=%s)",
                       m_expectedSessionId.empty() ? "<any>" : m_expectedSessionId.c_str(),
                       m_vm.empty() ? "<any>" : m_vm.c_str());
        }
    }

    TicketResult StreamTicketVerifier::Verify(const std::string& token, StreamPass& pass) const
    {
        pass = {};
        if (m_secret.empty())
            return TicketResult::Disabled;

        PassRules rules;
        rules.sessionId = m_expectedSessionId;
        rules.vm = m_vm;
        rules.nowSeconds = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        rules.isSignatureOf = [this](const std::string& text, const std::string& signature) {
            uint8_t expected[HMAC_SHA256_LEN];
            if (signature.size() != HMAC_SHA256_LEN) return false;
            if (!HmacSha256(m_secret, text, expected))
            {
                NLog::Error(LOG_TAG, "HMAC computation failed");
                return false;
            }
            return ConstantTimeEqual(expected, reinterpret_cast<const uint8_t*>(signature.data()), HMAC_SHA256_LEN);
        };
        return ReadPass(token, rules, pass);
    }

    std::string StreamTicketVerifier::ExtractTokenFromRequest(const std::string& request)
    {
        // Request line: "GET /ws?token=<value>[&...] HTTP/1.1"
        const size_t lineEnd = request.find("\r\n");
        const std::string line = request.substr(0, lineEnd == std::string::npos ? request.size() : lineEnd);

        const size_t q = line.find('?');
        if (q == std::string::npos) return {};

        const size_t sp = line.find(' ', q);
        const std::string query = line.substr(q + 1, (sp == std::string::npos ? line.size() : sp) - q - 1);

        size_t pos = 0;
        while (pos < query.size())
        {
            size_t amp = query.find('&', pos);
            if (amp == std::string::npos) amp = query.size();

            const std::string pair = query.substr(pos, amp - pos);
            const size_t eq = pair.find('=');
            if (eq != std::string::npos && pair.compare(0, eq, "token") == 0)
                return pair.substr(eq + 1);

            pos = amp + 1;
        }
        return {};
    }

    std::string StreamTicketVerifier::ExtractPathFromRequest(const std::string& request)
    {
        const size_t lineEnd = request.find("\r\n");
        const std::string line = request.substr(0, lineEnd == std::string::npos ? request.size() : lineEnd);

        const size_t sp1 = line.find(' ');
        if (sp1 == std::string::npos) return {};
        const size_t sp2 = line.find(' ', sp1 + 1);
        if (sp2 == std::string::npos) return {};

        std::string target = line.substr(sp1 + 1, sp2 - sp1 - 1);
        const size_t q = target.find('?');
        if (q != std::string::npos) target = target.substr(0, q);
        return target;
    }

} // namespace nsdk::transport_webrtc

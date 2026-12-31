/*
 * NimbusStream SDK — Authentication Manager
 * AMD ref: sdk/net/ (auth in Server/Client session setup)
 * Namespace: nsdk::net
 *
 * Handles session authentication: token validation, PIN pairing,
 * and session authorization. Supports pluggable auth backends.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "Session.h"

#include <string>
#include <functional>
#include <unordered_set>
#include <mutex>
#include <memory>

namespace nsdk::net
{
    class AuthManager
    {
    public:
        typedef std::shared_ptr<AuthManager> Ptr;

        /// Auth result returned by validation methods.
        enum class AuthResult
        {
            GRANTED,
            DENIED,
            EXPIRED,
            INVALID_TOKEN,
            RATE_LIMITED
        };

        /// Pluggable token validator callback.
        using TokenValidator = std::function<AuthResult(const std::string& token)>;

        AuthManager();
        ~AuthManager();

        // ── Configuration ────────────────────────────────────────────────────

        /// Set a custom token validator. If not set, all tokens are accepted.
        void SetTokenValidator(TokenValidator validator);

        /// Enable/disable PIN-based pairing (for local network discovery).
        void SetPINPairingEnabled(bool enable);

        /// Set the PIN for pairing. Only used if PIN pairing is enabled.
        void SetPIN(const std::string& pin);

        /// Generate a random 6-digit PIN.
        std::string GenerateRandomPIN();

        // ── Validation ───────────────────────────────────────────────────────

        /// Validate a session token.
        AuthResult ValidateToken(const std::string& token);

        /// Validate a PIN for pairing.
        AuthResult ValidatePIN(const std::string& pin);

        /// Authenticate a session. Sets auth token on success.
        AuthResult AuthenticateSession(Session::Ptr session, const std::string& token);

        // ── Token management ─────────────────────────────────────────────────

        /// Revoke a specific token (add to blacklist).
        void RevokeToken(const std::string& token);

        /// Check if a token has been revoked.
        bool IsTokenRevoked(const std::string& token) const;

        /// Clear all revoked tokens.
        void ClearRevokedTokens();

    private:
        TokenValidator              m_Validator;
        bool                        m_PINPairingEnabled = false;
        std::string                 m_PIN;
        std::unordered_set<std::string> m_RevokedTokens;
        mutable std::recursive_mutex m_Guard;
    };

} // namespace nsdk::net

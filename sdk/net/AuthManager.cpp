/*
 * NimbusStream SDK — Authentication Manager (Implementation)
 * Namespace: nsdk::net
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "AuthManager.h"

#include <random>
#include <sstream>
#include <iomanip>

namespace nsdk::net
{
    AuthManager::AuthManager() = default;
    AuthManager::~AuthManager() = default;

    void AuthManager::SetTokenValidator(TokenValidator validator)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Validator = std::move(validator);
    }

    void AuthManager::SetPINPairingEnabled(bool enable)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_PINPairingEnabled = enable;
    }

    void AuthManager::SetPIN(const std::string& pin)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_PIN = pin;
    }

    std::string AuthManager::GenerateRandomPIN()
    {
        std::random_device rd;
        std::mt19937 gen(rd());
        std::uniform_int_distribution<int> dist(100000, 999999);

        std::string pin = std::to_string(dist(gen));

        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_PIN = pin;
        return pin;
    }

    AuthManager::AuthResult AuthManager::ValidateToken(const std::string& token)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (token.empty())
        {
            return AuthResult::INVALID_TOKEN;
        }

        if (IsTokenRevoked(token))
        {
            return AuthResult::DENIED;
        }

        if (m_Validator)
        {
            return m_Validator(token);
        }

        // No validator set — accept all tokens (development mode)
        return AuthResult::GRANTED;
    }

    AuthManager::AuthResult AuthManager::ValidatePIN(const std::string& pin)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (!m_PINPairingEnabled)
        {
            return AuthResult::DENIED;
        }

        if (pin.empty() || m_PIN.empty())
        {
            return AuthResult::INVALID_TOKEN;
        }

        // Constant-time comparison to prevent timing attacks
        if (pin.length() != m_PIN.length())
        {
            return AuthResult::DENIED;
        }

        volatile int diff = 0;
        for (size_t i = 0; i < pin.length(); ++i)
        {
            diff |= (pin[i] ^ m_PIN[i]);
        }

        return (diff == 0) ? AuthResult::GRANTED : AuthResult::DENIED;
    }

    AuthManager::AuthResult AuthManager::AuthenticateSession(Session::Ptr session, const std::string& token)
    {
        if (session == nullptr)
        {
            return AuthResult::DENIED;
        }

        session->SetState(Session::State::AUTHENTICATING);

        AuthResult result = ValidateToken(token);

        if (result == AuthResult::GRANTED)
        {
            session->SetAuthToken(token);
            session->SetState(Session::State::CONNECTED);
        }
        else
        {
            session->SetState(Session::State::DISCONNECTED);
        }

        return result;
    }

    void AuthManager::RevokeToken(const std::string& token)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_RevokedTokens.insert(token);
    }

    bool AuthManager::IsTokenRevoked(const std::string& token) const
    {
        // Thread-safe: acquires lock for public callers.
        // Internal callers (ValidateToken) already hold m_Guard,
        // so we use recursive_mutex to allow re-entrant locking.
        // Note: m_Guard was changed to std::recursive_mutex to support this.
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_RevokedTokens.find(token) != m_RevokedTokens.end();
    }

    void AuthManager::ClearRevokedTokens()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_RevokedTokens.clear();
    }

} // namespace nsdk::net

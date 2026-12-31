/*
 * NimbusStream SDK — ECDH Key Exchange (mbedTLS)
 * AMD ref: sdk/util/encryption/ (key exchange)
 * Namespace: nsdk::util
 *
 * X25519 Elliptic Curve Diffie-Hellman key agreement using mbedTLS.
 * Generates ephemeral key pairs and derives shared secrets for
 * session encryption (AES-256-GCM via NCipher/AESEncryptor).
 *
 * Used for:
 *   - Initial key exchange between server and native client
 *   - mTLS session key derivation for OCI host-to-orchestrator
 *   - Pre-shared key rotation
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>
#include <cstddef>
#include <vector>
#include <memory>

// Forward-declare mbedTLS types
struct mbedtls_ecdh_context;
struct mbedtls_ctr_drbg_context;
struct mbedtls_entropy_context;

namespace nsdk::util
{
    class KeyExchange
    {
    public:
        typedef std::shared_ptr<KeyExchange> Ptr;

        static constexpr size_t PUBLIC_KEY_SIZE  = 32;  // X25519 public key
        static constexpr size_t SHARED_SECRET_SIZE = 32; // Derived shared secret

        KeyExchange();
        ~KeyExchange();

        // Non-copyable
        KeyExchange(const KeyExchange&) = delete;
        KeyExchange& operator=(const KeyExchange&) = delete;

        /// Generate an ephemeral X25519 key pair.
        bool GenerateKeyPair();

        /// Get our public key (to send to the peer).
        const std::vector<uint8_t>& GetPublicKey() const { return m_PublicKey; }

        /// Set the peer's public key and derive the shared secret.
        bool DeriveSharedSecret(const uint8_t* peerPublicKey, size_t peerKeySize);

        /// Get the derived shared secret (32 bytes, suitable for AES-256 key).
        const std::vector<uint8_t>& GetSharedSecret() const { return m_SharedSecret; }

        /// Check if a key pair has been generated.
        bool HasKeyPair() const { return m_HasKeyPair; }

        /// Check if a shared secret has been derived.
        bool HasSharedSecret() const { return m_HasSharedSecret; }

        /// Securely erase all key material.
        void Clear();

    private:
        void InitContexts();
        void FreeContexts();

        mbedtls_ecdh_context*       m_pEcdhCtx      = nullptr;
        mbedtls_ctr_drbg_context*   m_pDrbgCtx      = nullptr;
        mbedtls_entropy_context*    m_pEntropyCtx    = nullptr;

        std::vector<uint8_t>        m_PublicKey;
        std::vector<uint8_t>        m_SharedSecret;
        bool                        m_HasKeyPair     = false;
        bool                        m_HasSharedSecret = false;
    };

} // namespace nsdk::util

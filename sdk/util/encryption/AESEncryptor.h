/*
 * NimbusStream SDK — AES-256-GCM Encryptor (mbedTLS)
 * AMD ref: sdk/util/encryption/ (ssdk::util::NCipher)
 * Namespace: nsdk::util
 *
 * Simplified AES-256-GCM interface using mbedTLS (not OpenSSL).
 * The AMD SDK uses mbedTLS for all crypto (see .amd-sdk-ref/mbedtls-custom/).
 *
 * This is a higher-level wrapper around NCipher for cases where
 * the caller wants std::vector<uint8_t> in/out rather than raw buffers.
 * Internally delegates to mbedTLS gcm + ctr_drbg + entropy.
 *
 * Wire format: [12-byte nonce][ciphertext][16-byte GCM tag]
 * (No flags prefix — simpler than NCipher's wire format)
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <vector>
#include <cstdint>
#include <string>
#include <memory>

// Forward-declare mbedtls types
struct mbedtls_gcm_context;
struct mbedtls_ctr_drbg_context;
struct mbedtls_entropy_context;

namespace nsdk::util
{
    class AESEncryptor
    {
    public:
        typedef std::shared_ptr<AESEncryptor> Ptr;

        static constexpr size_t KEY_SIZE    = 32;   // 256 bits
        static constexpr size_t KEY_BITS    = 256;
        static constexpr size_t IV_SIZE     = 12;   // 96 bits (GCM recommended)
        static constexpr size_t TAG_SIZE    = 16;   // 128-bit auth tag

        AESEncryptor();
        ~AESEncryptor();

        // Prevent copy
        AESEncryptor(const AESEncryptor&) = delete;
        AESEncryptor& operator=(const AESEncryptor&) = delete;

        // ── Key management ───────────────────────────────────────────────────

        /// Set the encryption key (must be KEY_SIZE bytes).
        bool SetKey(const uint8_t* key, size_t keySize);

        /// Set the encryption key from a hex string (64 hex chars).
        bool SetKeyFromHex(const std::string& hexKey);

        /// Generate a random key using mbedTLS CTR-DRBG CSPRNG.
        bool GenerateRandomKey();

        /// Get the current key (for key exchange).
        const std::vector<uint8_t>& GetKey() const { return m_Key; }

        // ── Encrypt / Decrypt ────────────────────────────────────────────────

        /// Encrypt plaintext with AES-256-GCM.
        /// Output format: [IV (12 bytes)] [ciphertext] [tag (16 bytes)]
        bool Encrypt(const uint8_t* plaintext, size_t plaintextSize,
                     std::vector<uint8_t>& output);

        /// Encrypt with additional authenticated data (AAD).
        bool Encrypt(const uint8_t* plaintext, size_t plaintextSize,
                     const uint8_t* aad, size_t aadSize,
                     std::vector<uint8_t>& output);

        /// Decrypt ciphertext produced by Encrypt().
        /// Input format: [IV (12 bytes)] [ciphertext] [tag (16 bytes)]
        bool Decrypt(const uint8_t* ciphertext, size_t ciphertextSize,
                     std::vector<uint8_t>& plaintext);

        /// Decrypt with additional authenticated data (AAD).
        bool Decrypt(const uint8_t* ciphertext, size_t ciphertextSize,
                     const uint8_t* aad, size_t aadSize,
                     std::vector<uint8_t>& plaintext);

        // ── Queries ──────────────────────────────────────────────────────────

        bool HasKey() const { return !m_Key.empty(); }

        /// Calculate the output size for a given plaintext size.
        static size_t GetEncryptedSize(size_t plaintextSize)
        {
            return IV_SIZE + plaintextSize + TAG_SIZE;
        }

    private:
        bool InitContexts();
        void FreeContexts();
        bool GenerateIV(uint8_t* iv);
        static void SecureZero(void* ptr, size_t len);

        std::vector<uint8_t>        m_Key;
        mbedtls_gcm_context*        m_pGcmCtx       = nullptr;
        mbedtls_ctr_drbg_context*   m_pDrbgCtx      = nullptr;
        mbedtls_entropy_context*    m_pEntropyCtx    = nullptr;
        bool                        m_Initialized    = false;
    };

} // namespace nsdk::util

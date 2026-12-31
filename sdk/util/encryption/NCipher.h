/*
 * NimbusStream SDK — AES-256-GCM Authenticated Encryption (Header)
 *
 * Production cipher using Mbed TLS (https://github.com/Mbed-TLS/mbedtls).
 * Replaces AMD's AES-128-CBC (AESPSKCipher) with AES-256-GCM for:
 *   - Authenticated encryption (AEAD) — prevents tampering
 *   - No padding oracle attacks (GCM is a stream cipher mode)
 *   - 256-bit key strength
 *   - 12-byte random nonce per message (NIST SP 800-38D recommended)
 *   - 16-byte authentication tag per message
 *
 * Wire format (compatible with transport layer):
 *   [2-byte flags][12-byte nonce][encrypted payload][16-byte GCM tag]
 *   Flags: 0x0002 = AES-256-GCM scheme
 *
 * Key derivation: PBKDF2-SHA-256 from passphrase (or raw 32-byte key).
 *
 * Thread safety: Each NCipher instance is NOT thread-safe.
 *   Use one instance per thread, or protect with external mutex.
 *   (Transport layer already serializes per-subscriber sends.)
 *
 * Namespace: nsdk::util
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>
#include <cstddef>
#include <memory>
#include <string>

// Forward-declare mbedtls types to avoid header pollution
struct mbedtls_gcm_context;
struct mbedtls_ctr_drbg_context;
struct mbedtls_entropy_context;

namespace nsdk::util
{
    class NCipher
    {
    public:
        // ── Constants ────────────────────────────────────────────────────
        static constexpr size_t KEY_SIZE    = 32;   // AES-256
        static constexpr size_t KEY_BITS    = 256;
        static constexpr size_t NONCE_SIZE  = 12;   // GCM recommended nonce
        static constexpr size_t TAG_SIZE    = 16;   // GCM authentication tag
        static constexpr size_t BLOCK_SIZE  = 16;   // AES block size
        static constexpr size_t FLAGS_SIZE  = 2;    // Wire format flags

        // Wire format flag values
        static constexpr uint16_t FLAGS_SCHEME_GCM = 0x0002;

        // PBKDF2 iteration count (OWASP 2024 recommendation for SHA-256)
        static constexpr uint32_t PBKDF2_ITERATIONS = 600000;
        static constexpr size_t   PBKDF2_SALT_SIZE  = 16;

        typedef std::shared_ptr<NCipher> Ptr;

        // ── Construction ─────────────────────────────────────────────────

        // Construct from passphrase — derives 256-bit key via PBKDF2-SHA-256.
        // Optional salt; if nullptr, uses a fixed application salt.
        explicit NCipher(const char* passphrase,
                         const void* salt = nullptr, size_t saltSize = 0);

        // Construct from raw 32-byte key (for pre-shared key scenarios).
        explicit NCipher(const void* key);

        ~NCipher();

        // Non-copyable, movable
        NCipher(const NCipher&) = delete;
        NCipher& operator=(const NCipher&) = delete;
        NCipher(NCipher&& other) noexcept;
        NCipher& operator=(NCipher&& other) noexcept;

        // ── Buffer size queries ──────────────────────────────────────────

        // Returns required ciphertext buffer size for a given cleartext size.
        // = FLAGS_SIZE + NONCE_SIZE + clearTextSize + TAG_SIZE
        size_t GetCipherTextBufferSize(size_t clearTextSize) const noexcept;

        // Returns maximum cleartext size for a given ciphertext buffer size.
        // = cipherTextSize - FLAGS_SIZE - NONCE_SIZE - TAG_SIZE
        size_t GetClearTextBufferSize(size_t cipherTextSize) const noexcept;

        // ── Encrypt / Decrypt ────────────────────────────────────────────

        // Encrypt cleartext into ciphertext buffer.
        // cipherText must be at least GetCipherTextBufferSize(clearTextSize) bytes.
        // On success, *cipherTextSize receives actual bytes written.
        // Returns true on success, false on failure.
        bool Encrypt(const void* clearText, size_t clearTextSize,
                     void* cipherText, size_t* cipherTextSize);

        // Decrypt ciphertext into cleartext buffer.
        // clearText must be at least GetClearTextBufferSize(cipherTextSize) bytes.
        // On success:
        //   *clearTextOfs = 0 (no offset for GCM, unlike CBC which has a header)
        //   *clearTextSize = actual cleartext bytes
        // Returns true on success (including authentication tag verification).
        // Returns false if authentication fails (tampered data).
        bool Decrypt(const void* cipherText, size_t cipherTextSize,
                     void* clearText, size_t* clearTextOfs, size_t* clearTextSize);

        // ── Key management ───────────────────────────────────────────────

        // Re-derive key from a new passphrase.
        bool SetPassphrase(const char* passphrase);

        // Check if cipher is properly initialized.
        bool IsValid() const noexcept { return m_Initialized; }

    private:
        void InitGCM();
        void Cleanup();
        bool GenerateNonce(uint8_t* nonce, size_t nonceSize);

        uint8_t m_Key[KEY_SIZE];

        // Mbed TLS contexts (opaque pointers to avoid header inclusion)
        mbedtls_gcm_context*      m_pGcmCtx;
        mbedtls_ctr_drbg_context* m_pDrbgCtx;
        mbedtls_entropy_context*  m_pEntropyCtx;

        // Optional salt for PBKDF2
        std::unique_ptr<uint8_t[]> m_Salt;
        size_t m_SaltSize;

        bool m_Initialized;
    };

} // namespace nsdk::util

// Convenience alias used by transport layer
namespace nsdk::transport_nimbus
{
    using NCipher = nsdk::util::NCipher;
}

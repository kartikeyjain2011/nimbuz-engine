/*
 * NimbusStream SDK — AES-256-GCM Authenticated Encryption (Implementation)
 *
 * Production cipher using Mbed TLS 3.x API.
 * References:
 *   - NIST SP 800-38D: Recommendation for GCM Mode
 *   - NIST SP 800-132: PBKDF Recommendation
 *   - Mbed TLS: https://github.com/Mbed-TLS/mbedtls
 *
 * Wire format per encrypted message:
 *   Byte 0-1:   Flags (network byte order) — 0x0002 = AES-256-GCM
 *   Byte 2-13:  Nonce (12 bytes, random per message)
 *   Byte 14..N: Encrypted payload (same size as cleartext)
 *   Byte N+1..N+16: GCM authentication tag (16 bytes)
 *
 * Total overhead: 2 + 12 + 16 = 30 bytes per message.
 *
 * Namespace: nsdk::util
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "NCipher.h"

#include <mbedtls/gcm.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/pkcs5.h>
#include <mbedtls/md.h>
#include <mbedtls/error.h>

#include <cstring>
#include <cstdlib>

#ifndef _WIN32
    #include <arpa/inet.h>
#else
    #include <winsock2.h>
#endif

namespace
{
    // Application-level fixed salt when caller provides none.
    // This is NOT a secret — it prevents rainbow table attacks on the passphrase.
    static constexpr uint8_t DEFAULT_SALT[] = {
        0x4E, 0x69, 0x6D, 0x62, 0x75, 0x73, 0x53, 0x74,  // "NimbusSt"
        0x72, 0x65, 0x61, 0x6D, 0x53, 0x44, 0x4B, 0x21   // "reamSDK!"
    };
    static constexpr size_t DEFAULT_SALT_SIZE = sizeof(DEFAULT_SALT);

    // Personalization string for CTR-DRBG seeding
    static constexpr char DRBG_PERS[] = "nsdk_ncipher_aes256gcm";

    // Secure memory wipe that won't be optimized away
    inline void SecureZero(void* ptr, size_t len)
    {
        volatile uint8_t* p = static_cast<volatile uint8_t*>(ptr);
        while (len--)
        {
            *p++ = 0;
        }
    }
}

namespace nsdk::util
{
    // ─────────────────────────────────────────────────────────────────────────
    // Construction from passphrase
    // ─────────────────────────────────────────────────────────────────────────

    NCipher::NCipher(const char* passphrase, const void* salt, size_t saltSize)
        : m_pGcmCtx(nullptr)
        , m_pDrbgCtx(nullptr)
        , m_pEntropyCtx(nullptr)
        , m_SaltSize(0)
        , m_Initialized(false)
    {
        std::memset(m_Key, 0, KEY_SIZE);

        // Store salt
        if (salt != nullptr && saltSize > 0)
        {
            m_SaltSize = saltSize;
            m_Salt = std::make_unique<uint8_t[]>(m_SaltSize);
            std::memcpy(m_Salt.get(), salt, m_SaltSize);
        }
        else
        {
            m_SaltSize = DEFAULT_SALT_SIZE;
            m_Salt = std::make_unique<uint8_t[]>(m_SaltSize);
            std::memcpy(m_Salt.get(), DEFAULT_SALT, m_SaltSize);
        }

        if (passphrase != nullptr)
        {
            SetPassphrase(passphrase);
        }

        InitGCM();
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Construction from raw key
    // ─────────────────────────────────────────────────────────────────────────

    NCipher::NCipher(const void* key)
        : m_pGcmCtx(nullptr)
        , m_pDrbgCtx(nullptr)
        , m_pEntropyCtx(nullptr)
        , m_SaltSize(0)
        , m_Initialized(false)
    {
        std::memset(m_Key, 0, KEY_SIZE);

        if (key != nullptr)
        {
            std::memcpy(m_Key, key, KEY_SIZE);
        }

        InitGCM();
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Destructor — secure cleanup
    // ─────────────────────────────────────────────────────────────────────────

    NCipher::~NCipher()
    {
        Cleanup();
        SecureZero(m_Key, KEY_SIZE);
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Move semantics
    // ─────────────────────────────────────────────────────────────────────────

    NCipher::NCipher(NCipher&& other) noexcept
        : m_pGcmCtx(other.m_pGcmCtx)
        , m_pDrbgCtx(other.m_pDrbgCtx)
        , m_pEntropyCtx(other.m_pEntropyCtx)
        , m_Salt(std::move(other.m_Salt))
        , m_SaltSize(other.m_SaltSize)
        , m_Initialized(other.m_Initialized)
    {
        std::memcpy(m_Key, other.m_Key, KEY_SIZE);
        SecureZero(other.m_Key, KEY_SIZE);
        other.m_pGcmCtx = nullptr;
        other.m_pDrbgCtx = nullptr;
        other.m_pEntropyCtx = nullptr;
        other.m_Initialized = false;
    }

    NCipher& NCipher::operator=(NCipher&& other) noexcept
    {
        if (this != &other)
        {
            Cleanup();
            SecureZero(m_Key, KEY_SIZE);

            std::memcpy(m_Key, other.m_Key, KEY_SIZE);
            m_pGcmCtx = other.m_pGcmCtx;
            m_pDrbgCtx = other.m_pDrbgCtx;
            m_pEntropyCtx = other.m_pEntropyCtx;
            m_Salt = std::move(other.m_Salt);
            m_SaltSize = other.m_SaltSize;
            m_Initialized = other.m_Initialized;

            SecureZero(other.m_Key, KEY_SIZE);
            other.m_pGcmCtx = nullptr;
            other.m_pDrbgCtx = nullptr;
            other.m_pEntropyCtx = nullptr;
            other.m_Initialized = false;
        }
        return *this;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Initialize GCM context and CSPRNG
    // ─────────────────────────────────────────────────────────────────────────

    void NCipher::InitGCM()
    {
        Cleanup();

        // Allocate contexts
        m_pEntropyCtx = new mbedtls_entropy_context;
        m_pDrbgCtx    = new mbedtls_ctr_drbg_context;
        m_pGcmCtx     = new mbedtls_gcm_context;

        mbedtls_entropy_init(m_pEntropyCtx);
        mbedtls_ctr_drbg_init(m_pDrbgCtx);
        mbedtls_gcm_init(m_pGcmCtx);

        // Seed the CSPRNG
        int ret = mbedtls_ctr_drbg_seed(
            m_pDrbgCtx, mbedtls_entropy_func, m_pEntropyCtx,
            reinterpret_cast<const unsigned char*>(DRBG_PERS),
            sizeof(DRBG_PERS) - 1);

        if (ret != 0)
        {
            Cleanup();
            return;
        }

        // Set the AES-256-GCM key
        ret = mbedtls_gcm_setkey(m_pGcmCtx, MBEDTLS_CIPHER_ID_AES,
                                 m_Key, static_cast<unsigned int>(KEY_BITS));
        if (ret != 0)
        {
            Cleanup();
            return;
        }

        m_Initialized = true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Cleanup — free all mbedtls contexts
    // ─────────────────────────────────────────────────────────────────────────

    void NCipher::Cleanup()
    {
        m_Initialized = false;

        if (m_pGcmCtx != nullptr)
        {
            mbedtls_gcm_free(m_pGcmCtx);
            delete m_pGcmCtx;
            m_pGcmCtx = nullptr;
        }
        if (m_pDrbgCtx != nullptr)
        {
            mbedtls_ctr_drbg_free(m_pDrbgCtx);
            delete m_pDrbgCtx;
            m_pDrbgCtx = nullptr;
        }
        if (m_pEntropyCtx != nullptr)
        {
            mbedtls_entropy_free(m_pEntropyCtx);
            delete m_pEntropyCtx;
            m_pEntropyCtx = nullptr;
        }
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Generate cryptographically secure random nonce
    // ─────────────────────────────────────────────────────────────────────────

    bool NCipher::GenerateNonce(uint8_t* nonce, size_t nonceSize)
    {
        if (m_pDrbgCtx == nullptr)
        {
            return false;
        }
        return mbedtls_ctr_drbg_random(m_pDrbgCtx, nonce, nonceSize) == 0;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Buffer size queries
    // ─────────────────────────────────────────────────────────────────────────

    size_t NCipher::GetCipherTextBufferSize(size_t clearTextSize) const noexcept
    {
        // [flags:2][nonce:12][ciphertext:clearTextSize][tag:16]
        return FLAGS_SIZE + NONCE_SIZE + clearTextSize + TAG_SIZE;
    }

    size_t NCipher::GetClearTextBufferSize(size_t cipherTextSize) const noexcept
    {
        size_t overhead = FLAGS_SIZE + NONCE_SIZE + TAG_SIZE;
        if (cipherTextSize <= overhead)
        {
            return 0;
        }
        return cipherTextSize - overhead;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Encrypt — AES-256-GCM
    //
    // Wire format:
    //   [2-byte flags (network order)][12-byte nonce][ciphertext][16-byte tag]
    // ─────────────────────────────────────────────────────────────────────────

    bool NCipher::Encrypt(const void* clearText, size_t clearTextSize,
                          void* cipherText, size_t* cipherTextSize)
    {
        if (!m_Initialized || clearText == nullptr || cipherText == nullptr ||
            cipherTextSize == nullptr || clearTextSize == 0)
        {
            return false;
        }

        size_t requiredSize = GetCipherTextBufferSize(clearTextSize);
        uint8_t* out = static_cast<uint8_t*>(cipherText);

        // 1. Write flags (network byte order)
        uint16_t flags = htons(FLAGS_SCHEME_GCM);
        std::memcpy(out, &flags, FLAGS_SIZE);
        out += FLAGS_SIZE;

        // 2. Generate random nonce
        uint8_t nonce[NONCE_SIZE];
        if (!GenerateNonce(nonce, NONCE_SIZE))
        {
            return false;
        }
        std::memcpy(out, nonce, NONCE_SIZE);
        out += NONCE_SIZE;

        // 3. Encrypt with GCM — ciphertext goes right after nonce
        uint8_t tag[TAG_SIZE];

        int ret = mbedtls_gcm_crypt_and_tag(
            m_pGcmCtx,
            MBEDTLS_GCM_ENCRYPT,
            clearTextSize,                                  // input length
            nonce, NONCE_SIZE,                              // nonce
            nullptr, 0,                                     // no additional data (AAD)
            static_cast<const unsigned char*>(clearText),   // input
            out,                                            // output (ciphertext)
            TAG_SIZE,                                       // tag length
            tag);                                           // tag output

        if (ret != 0)
        {
            return false;
        }

        out += clearTextSize;

        // 4. Append authentication tag
        std::memcpy(out, tag, TAG_SIZE);

        *cipherTextSize = requiredSize;
        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Decrypt — AES-256-GCM with authentication verification
    //
    // Returns false if authentication tag doesn't match (tampered data).
    // ─────────────────────────────────────────────────────────────────────────

    bool NCipher::Decrypt(const void* cipherText, size_t cipherTextSize,
                          void* clearText, size_t* clearTextOfs, size_t* clearTextSize)
    {
        if (!m_Initialized || cipherText == nullptr || clearText == nullptr ||
            clearTextOfs == nullptr || clearTextSize == nullptr)
        {
            return false;
        }

        size_t overhead = FLAGS_SIZE + NONCE_SIZE + TAG_SIZE;
        if (cipherTextSize <= overhead)
        {
            return false;
        }

        const uint8_t* in = static_cast<const uint8_t*>(cipherText);

        // 1. Read and verify flags
        uint16_t flags;
        std::memcpy(&flags, in, FLAGS_SIZE);
        flags = ntohs(flags);
        in += FLAGS_SIZE;

        if (flags != FLAGS_SCHEME_GCM)
        {
            // Unknown encryption scheme — reject
            return false;
        }

        // 2. Extract nonce
        const uint8_t* nonce = in;
        in += NONCE_SIZE;

        // 3. Calculate payload size
        size_t payloadSize = cipherTextSize - overhead;
        const uint8_t* encryptedPayload = in;
        in += payloadSize;

        // 4. Extract authentication tag
        const uint8_t* tag = in;

        // 5. Decrypt and verify authentication tag
        int ret = mbedtls_gcm_auth_decrypt(
            m_pGcmCtx,
            payloadSize,                                    // input length
            nonce, NONCE_SIZE,                              // nonce
            nullptr, 0,                                     // no AAD
            tag, TAG_SIZE,                                  // authentication tag
            encryptedPayload,                               // input (ciphertext)
            static_cast<unsigned char*>(clearText));         // output (cleartext)

        if (ret != 0)
        {
            // Authentication failed — data was tampered with or wrong key
            SecureZero(clearText, payloadSize);
            return false;
        }

        *clearTextOfs = 0;
        *clearTextSize = payloadSize;
        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // SetPassphrase — PBKDF2-SHA-256 key derivation
    //
    // Derives a 256-bit key from the passphrase using PBKDF2 with SHA-256.
    // Iteration count follows OWASP 2024 recommendations (600,000).
    // ─────────────────────────────────────────────────────────────────────────

    bool NCipher::SetPassphrase(const char* passphrase)
    {
        if (passphrase == nullptr)
        {
            return false;
        }

        size_t passphraseLen = std::strlen(passphrase);
        if (passphraseLen == 0)
        {
            return false;
        }

        // Use stored salt (or default)
        const uint8_t* salt = m_Salt ? m_Salt.get() : DEFAULT_SALT;
        size_t saltLen = m_Salt ? m_SaltSize : DEFAULT_SALT_SIZE;

        // PBKDF2-SHA-256 key derivation
        const mbedtls_md_info_t* mdInfo = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
        if (mdInfo == nullptr)
        {
            return false;
        }

        mbedtls_md_context_t mdCtx;
        mbedtls_md_init(&mdCtx);

        int ret = mbedtls_md_setup(&mdCtx, mdInfo, 1); // 1 = HMAC
        if (ret != 0)
        {
            mbedtls_md_free(&mdCtx);
            return false;
        }

        uint8_t derivedKey[KEY_SIZE];
        ret = mbedtls_pkcs5_pbkdf2_hmac(
            &mdCtx,
            reinterpret_cast<const unsigned char*>(passphrase), passphraseLen,
            salt, saltLen,
            PBKDF2_ITERATIONS,
            KEY_SIZE,
            derivedKey);

        mbedtls_md_free(&mdCtx);

        if (ret != 0)
        {
            SecureZero(derivedKey, KEY_SIZE);
            return false;
        }

        // Store derived key and reinitialize GCM context
        std::memcpy(m_Key, derivedKey, KEY_SIZE);
        SecureZero(derivedKey, KEY_SIZE);

        // Re-initialize GCM with new key
        if (m_pGcmCtx != nullptr)
        {
            mbedtls_gcm_free(m_pGcmCtx);
            mbedtls_gcm_init(m_pGcmCtx);
            int setKeyRet = mbedtls_gcm_setkey(
                m_pGcmCtx, MBEDTLS_CIPHER_ID_AES,
                m_Key, static_cast<unsigned int>(KEY_BITS));
            if (setKeyRet != 0)
            {
                m_Initialized = false;
                return false;
            }
        }

        return true;
    }

} // namespace nsdk::util

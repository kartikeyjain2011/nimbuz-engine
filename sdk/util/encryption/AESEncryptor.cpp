/*
 * NimbusStream SDK — AES-256-GCM Encryptor (mbedTLS Implementation)
 * Namespace: nsdk::util
 *
 * Uses mbedTLS (https://github.com/Mbed-TLS/mbedtls) for all crypto,
 * matching the AMD SDK's dependency on mbedtls-custom.
 *
 * API calls used:
 *   mbedtls_gcm_init / mbedtls_gcm_setkey / mbedtls_gcm_free
 *   mbedtls_gcm_crypt_and_tag (encrypt)
 *   mbedtls_gcm_auth_decrypt (decrypt with tag verification)
 *   mbedtls_entropy_init / mbedtls_entropy_func
 *   mbedtls_ctr_drbg_init / mbedtls_ctr_drbg_seed / mbedtls_ctr_drbg_random
 *
 * Reference: NIST SP 800-38D (GCM), mbedTLS commit 107ea89d
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "AESEncryptor.h"

#include <mbedtls/gcm.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>

#include <cstring>
#include <cstdio>

namespace
{
    static constexpr char DRBG_PERS[] = "nsdk_aes_encryptor";
}

namespace nsdk::util
{
    // ─────────────────────────────────────────────────────────────────────────
    // Secure memory wipe — volatile to prevent compiler optimization
    // ─────────────────────────────────────────────────────────────────────────

    void AESEncryptor::SecureZero(void* ptr, size_t len)
    {
        volatile uint8_t* p = static_cast<volatile uint8_t*>(ptr);
        while (len--)
        {
            *p++ = 0;
        }
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Construction / Destruction
    // ─────────────────────────────────────────────────────────────────────────

    AESEncryptor::AESEncryptor() = default;

    AESEncryptor::~AESEncryptor()
    {
        FreeContexts();

        if (!m_Key.empty())
        {
            SecureZero(m_Key.data(), m_Key.size());
            m_Key.clear();
        }
    }

    // ─────────────────────────────────────────────────────────────────────────
    // InitContexts — allocate and seed mbedTLS contexts
    // ─────────────────────────────────────────────────────────────────────────

    bool AESEncryptor::InitContexts()
    {
        FreeContexts();

        m_pEntropyCtx = new mbedtls_entropy_context;
        m_pDrbgCtx    = new mbedtls_ctr_drbg_context;
        m_pGcmCtx     = new mbedtls_gcm_context;

        mbedtls_entropy_init(m_pEntropyCtx);
        mbedtls_ctr_drbg_init(m_pDrbgCtx);
        mbedtls_gcm_init(m_pGcmCtx);

        // Seed CTR-DRBG from entropy source
        int ret = mbedtls_ctr_drbg_seed(
            m_pDrbgCtx,
            mbedtls_entropy_func,
            m_pEntropyCtx,
            reinterpret_cast<const unsigned char*>(DRBG_PERS),
            sizeof(DRBG_PERS) - 1);

        if (ret != 0)
        {
            FreeContexts();
            return false;
        }

        // Set AES-256 key on GCM context
        ret = mbedtls_gcm_setkey(
            m_pGcmCtx,
            MBEDTLS_CIPHER_ID_AES,
            m_Key.data(),
            static_cast<unsigned int>(KEY_BITS));

        if (ret != 0)
        {
            FreeContexts();
            return false;
        }

        m_Initialized = true;
        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // FreeContexts — cleanup mbedTLS state
    // ─────────────────────────────────────────────────────────────────────────

    void AESEncryptor::FreeContexts()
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
    // GenerateIV — 12-byte random nonce via CTR-DRBG
    // ─────────────────────────────────────────────────────────────────────────

    bool AESEncryptor::GenerateIV(uint8_t* iv)
    {
        if (m_pDrbgCtx == nullptr) return false;
        return mbedtls_ctr_drbg_random(m_pDrbgCtx, iv, IV_SIZE) == 0;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Key management
    // ─────────────────────────────────────────────────────────────────────────

    bool AESEncryptor::SetKey(const uint8_t* key, size_t keySize)
    {
        if (key == nullptr || keySize != KEY_SIZE) return false;

        m_Key.assign(key, key + keySize);
        return InitContexts();
    }

    bool AESEncryptor::SetKeyFromHex(const std::string& hexKey)
    {
        if (hexKey.length() != KEY_SIZE * 2) return false;

        std::vector<uint8_t> key(KEY_SIZE);
        for (size_t i = 0; i < KEY_SIZE; ++i)
        {
            unsigned int byte = 0;
            if (std::sscanf(hexKey.c_str() + i * 2, "%02x", &byte) != 1)
            {
                return false;
            }
            key[i] = static_cast<uint8_t>(byte);
        }

        return SetKey(key.data(), key.size());
    }

    bool AESEncryptor::GenerateRandomKey()
    {
        // Need entropy + DRBG just for key generation
        mbedtls_entropy_context entropy;
        mbedtls_ctr_drbg_context drbg;

        mbedtls_entropy_init(&entropy);
        mbedtls_ctr_drbg_init(&drbg);

        int ret = mbedtls_ctr_drbg_seed(
            &drbg, mbedtls_entropy_func, &entropy,
            reinterpret_cast<const unsigned char*>(DRBG_PERS),
            sizeof(DRBG_PERS) - 1);

        if (ret != 0)
        {
            mbedtls_ctr_drbg_free(&drbg);
            mbedtls_entropy_free(&entropy);
            return false;
        }

        m_Key.resize(KEY_SIZE);
        ret = mbedtls_ctr_drbg_random(&drbg, m_Key.data(), KEY_SIZE);

        mbedtls_ctr_drbg_free(&drbg);
        mbedtls_entropy_free(&entropy);

        if (ret != 0)
        {
            m_Key.clear();
            return false;
        }

        return InitContexts();
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Encrypt — AES-256-GCM via mbedtls_gcm_crypt_and_tag
    //
    // Output: [IV (12 bytes)] [ciphertext (same size as plaintext)] [tag (16 bytes)]
    // ─────────────────────────────────────────────────────────────────────────

    bool AESEncryptor::Encrypt(const uint8_t* plaintext, size_t plaintextSize,
                                std::vector<uint8_t>& output)
    {
        return Encrypt(plaintext, plaintextSize, nullptr, 0, output);
    }

    bool AESEncryptor::Encrypt(const uint8_t* plaintext, size_t plaintextSize,
                                const uint8_t* aad, size_t aadSize,
                                std::vector<uint8_t>& output)
    {
        if (!m_Initialized || plaintext == nullptr || plaintextSize == 0)
        {
            return false;
        }

        // Generate random 12-byte nonce
        uint8_t iv[IV_SIZE];
        if (!GenerateIV(iv))
        {
            return false;
        }

        // Allocate output: IV + ciphertext + tag
        size_t totalSize = IV_SIZE + plaintextSize + TAG_SIZE;
        output.resize(totalSize);

        // Copy IV to output prefix
        std::memcpy(output.data(), iv, IV_SIZE);

        // Encrypt
        uint8_t tag[TAG_SIZE];
        int ret = mbedtls_gcm_crypt_and_tag(
            m_pGcmCtx,
            MBEDTLS_GCM_ENCRYPT,
            plaintextSize,                          // input length
            iv, IV_SIZE,                            // nonce
            aad, aadSize,                           // additional authenticated data
            plaintext,                              // input plaintext
            output.data() + IV_SIZE,                // output ciphertext (after IV)
            TAG_SIZE,                               // tag length
            tag);                                   // tag output

        if (ret != 0)
        {
            output.clear();
            return false;
        }

        // Append tag after ciphertext
        std::memcpy(output.data() + IV_SIZE + plaintextSize, tag, TAG_SIZE);
        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Decrypt — AES-256-GCM via mbedtls_gcm_auth_decrypt
    //
    // Input: [IV (12 bytes)] [ciphertext] [tag (16 bytes)]
    // Returns false if authentication tag doesn't match (tampered data).
    // ─────────────────────────────────────────────────────────────────────────

    bool AESEncryptor::Decrypt(const uint8_t* ciphertext, size_t ciphertextSize,
                                std::vector<uint8_t>& plaintext)
    {
        return Decrypt(ciphertext, ciphertextSize, nullptr, 0, plaintext);
    }

    bool AESEncryptor::Decrypt(const uint8_t* ciphertext, size_t ciphertextSize,
                                const uint8_t* aad, size_t aadSize,
                                std::vector<uint8_t>& plaintext)
    {
        if (!m_Initialized || ciphertext == nullptr)
        {
            return false;
        }

        // Minimum: IV + 1 byte payload + tag
        size_t minSize = IV_SIZE + 1 + TAG_SIZE;
        if (ciphertextSize < minSize)
        {
            return false;
        }

        // Extract components
        const uint8_t* iv       = ciphertext;
        const uint8_t* encData  = ciphertext + IV_SIZE;
        size_t encDataSize      = ciphertextSize - IV_SIZE - TAG_SIZE;
        const uint8_t* tag      = ciphertext + IV_SIZE + encDataSize;

        plaintext.resize(encDataSize);

        // Decrypt and verify authentication tag
        int ret = mbedtls_gcm_auth_decrypt(
            m_pGcmCtx,
            encDataSize,                            // input length
            iv, IV_SIZE,                            // nonce
            aad, aadSize,                           // additional authenticated data
            tag, TAG_SIZE,                           // expected authentication tag
            encData,                                // input ciphertext
            plaintext.data());                      // output plaintext

        if (ret != 0)
        {
            // Authentication failed — data tampered or wrong key
            SecureZero(plaintext.data(), plaintext.size());
            plaintext.clear();
            return false;
        }

        return true;
    }

} // namespace nsdk::util

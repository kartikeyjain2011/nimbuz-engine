/*
 * NimbusStream SDK — ECDH Key Exchange (Implementation)
 * Namespace: nsdk::util
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "KeyExchange.h"

#include <mbedtls/ecdh.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/error.h>

#include <cstring>

namespace nsdk::util
{
    KeyExchange::KeyExchange()
    {
        InitContexts();
    }

    KeyExchange::~KeyExchange()
    {
        Clear();
        FreeContexts();
    }

    void KeyExchange::InitContexts()
    {
        m_pEcdhCtx = new mbedtls_ecdh_context;
        m_pDrbgCtx = new mbedtls_ctr_drbg_context;
        m_pEntropyCtx = new mbedtls_entropy_context;

        mbedtls_ecdh_init(m_pEcdhCtx);
        mbedtls_ctr_drbg_init(m_pDrbgCtx);
        mbedtls_entropy_init(m_pEntropyCtx);

        const char* pers = "nsdk_key_exchange";
        mbedtls_ctr_drbg_seed(m_pDrbgCtx, mbedtls_entropy_func, m_pEntropyCtx,
                               reinterpret_cast<const unsigned char*>(pers),
                               std::strlen(pers));
    }

    void KeyExchange::FreeContexts()
    {
        if (m_pEcdhCtx)    { mbedtls_ecdh_free(m_pEcdhCtx);       delete m_pEcdhCtx;    m_pEcdhCtx = nullptr; }
        if (m_pDrbgCtx)    { mbedtls_ctr_drbg_free(m_pDrbgCtx);   delete m_pDrbgCtx;    m_pDrbgCtx = nullptr; }
        if (m_pEntropyCtx) { mbedtls_entropy_free(m_pEntropyCtx);  delete m_pEntropyCtx; m_pEntropyCtx = nullptr; }
    }

    bool KeyExchange::GenerateKeyPair()
    {
        if (!m_pEcdhCtx || !m_pDrbgCtx) return false;

        // Setup the ECDH context with X25519 curve
        int ret = mbedtls_ecdh_setup(m_pEcdhCtx, MBEDTLS_ECP_DP_CURVE25519);
        if (ret != 0) return false;

        // Generate our key pair
        unsigned char pubBuf[PUBLIC_KEY_SIZE + 4]; // Extra space for length prefix
        size_t pubLen = 0;

        ret = mbedtls_ecdh_make_params(m_pEcdhCtx, &pubLen,
                                        pubBuf, sizeof(pubBuf),
                                        mbedtls_ctr_drbg_random, m_pDrbgCtx);
        if (ret != 0) return false;

        // Extract the public key bytes
        m_PublicKey.assign(pubBuf, pubBuf + pubLen);
        m_HasKeyPair = true;
        return true;
    }

    bool KeyExchange::DeriveSharedSecret(const uint8_t* peerPublicKey, size_t peerKeySize)
    {
        if (!m_HasKeyPair || !m_pEcdhCtx || !m_pDrbgCtx) return false;
        if (!peerPublicKey || peerKeySize == 0) return false;

        // Read the peer's public parameters
        const unsigned char* peerBuf = peerPublicKey;
        int ret = mbedtls_ecdh_read_params(m_pEcdhCtx, &peerBuf, peerBuf + peerKeySize);
        if (ret != 0) return false;

        // Derive the shared secret
        unsigned char secretBuf[SHARED_SECRET_SIZE];
        size_t secretLen = 0;

        ret = mbedtls_ecdh_calc_secret(m_pEcdhCtx, &secretLen,
                                        secretBuf, sizeof(secretBuf),
                                        mbedtls_ctr_drbg_random, m_pDrbgCtx);
        if (ret != 0) return false;

        m_SharedSecret.assign(secretBuf, secretBuf + secretLen);

        // Securely erase the temporary buffer
        mbedtls_platform_zeroize(secretBuf, sizeof(secretBuf));

        m_HasSharedSecret = true;
        return true;
    }

    void KeyExchange::Clear()
    {
        // Securely erase key material
        if (!m_PublicKey.empty())
        {
            mbedtls_platform_zeroize(m_PublicKey.data(), m_PublicKey.size());
            m_PublicKey.clear();
        }
        if (!m_SharedSecret.empty())
        {
            mbedtls_platform_zeroize(m_SharedSecret.data(), m_SharedSecret.size());
            m_SharedSecret.clear();
        }

        m_HasKeyPair = false;
        m_HasSharedSecret = false;

        // Re-initialize the ECDH context for potential reuse
        if (m_pEcdhCtx)
        {
            mbedtls_ecdh_free(m_pEcdhCtx);
            mbedtls_ecdh_init(m_pEcdhCtx);
        }
    }

} // namespace nsdk::util

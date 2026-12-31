/*
 * NimbusStream SDK — TLS Socket (mbedTLS Implementation)
 * Namespace: nsdk::net
 *
 * Full TLS client/server using Mbed TLS. Wraps TCPSocket with
 * mbedTLS ssl_context for encrypted stream I/O.
 *
 * mbedTLS BIO callbacks bridge the TLS layer to our Socket::Send/Receive,
 * so all platform-specific socket code stays in Socket.cpp.
 *
 * OCI / Cloudflare deployment notes:
 *   - SNI is mandatory for Cloudflare Tunnel (set via SetHostname)
 *   - ALPN "h2" enables HTTP/2 through OCI load balancers
 *   - mTLS between GPU hosts and orchestrator uses SetOwnCert
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "TLSSocket.h"

#include <mbedtls/ssl.h>
#include <mbedtls/ssl_ciphersuites.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/x509_crt.h>
#include <mbedtls/pk.h>
#include <mbedtls/error.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/debug.h>

#include <cstring>
#include <fstream>
#include <sstream>

namespace nsdk::net
{
    // ═════════════════════════════════════════════════════════════════════════
    // Construction / Destruction
    // ═════════════════════════════════════════════════════════════════════════

    TLSSocket::TLSSocket(Role role, AddressFamily family)
        : m_TCP(std::make_shared<TCPSocket>(family))
        , m_Role(role)
    {
        if (role == Role::Client)
        {
            m_VerifyRequired = true;
        }
        else
        {
            m_VerifyRequired = false;
        }
    }

    TLSSocket::TLSSocket(TCPSocket::Ptr tcpSocket, Role role)
        : m_TCP(std::move(tcpSocket))
        , m_Role(role)
    {
        if (role == Role::Client)
        {
            m_VerifyRequired = true;
        }
        else
        {
            m_VerifyRequired = false;
        }
    }

    TLSSocket::~TLSSocket()
    {
        Close();
        CleanupTLS();
    }

    // ═════════════════════════════════════════════════════════════════════════
    // TLS initialization
    // ═════════════════════════════════════════════════════════════════════════

    SocketResult TLSSocket::InitTLS()
    {
        if (m_TLSInitialized)
        {
            return SocketResult::OK;
        }

        // Allocate mbedTLS contexts
        m_pSSL     = new mbedtls_ssl_context;
        m_pConf    = new mbedtls_ssl_config;
        m_pCACert  = new mbedtls_x509_crt;
        m_pOwnCert = new mbedtls_x509_crt;
        m_pOwnKey  = new mbedtls_pk_context;
        m_pDrbg    = new mbedtls_ctr_drbg_context;
        m_pEntropy = new mbedtls_entropy_context;

        mbedtls_ssl_init(m_pSSL);
        mbedtls_ssl_config_init(m_pConf);
        mbedtls_x509_crt_init(m_pCACert);
        mbedtls_x509_crt_init(m_pOwnCert);
        mbedtls_pk_init(m_pOwnKey);
        mbedtls_ctr_drbg_init(m_pDrbg);
        mbedtls_entropy_init(m_pEntropy);

        // Seed the DRBG
        const char* pers = "nsdk_tls_socket";
        int ret = mbedtls_ctr_drbg_seed(m_pDrbg, mbedtls_entropy_func, m_pEntropy,
                                         reinterpret_cast<const unsigned char*>(pers),
                                         std::strlen(pers));
        if (ret != 0)
        {
            CleanupTLS();
            return MapMbedError(ret);
        }

        // Configure defaults
        int endpoint = (m_Role == Role::Client)
            ? MBEDTLS_SSL_IS_CLIENT
            : MBEDTLS_SSL_IS_SERVER;

        ret = mbedtls_ssl_config_defaults(m_pConf, endpoint,
                                           MBEDTLS_SSL_TRANSPORT_STREAM,
                                           MBEDTLS_SSL_PRESET_DEFAULT);
        if (ret != 0)
        {
            CleanupTLS();
            return MapMbedError(ret);
        }

        // Set RNG
        mbedtls_ssl_conf_rng(m_pConf, mbedtls_ctr_drbg_random, m_pDrbg);

        // Set verification mode
        mbedtls_ssl_conf_authmode(m_pConf,
            m_VerifyRequired ? MBEDTLS_SSL_VERIFY_REQUIRED
                             : MBEDTLS_SSL_VERIFY_OPTIONAL);

        // Set CA chain
        mbedtls_ssl_conf_ca_chain(m_pConf, m_pCACert, nullptr);

        // Set min/max TLS version
        mbedtls_ssl_conf_min_tls_version(m_pConf,
            static_cast<mbedtls_ssl_protocol_version>(
                (m_MinMajor << 8) | m_MinMinor));
        mbedtls_ssl_conf_max_tls_version(m_pConf,
            static_cast<mbedtls_ssl_protocol_version>(
                (m_MaxMajor << 8) | m_MaxMinor));

        // Set read timeout
        if (m_ReadTimeoutMs > 0)
        {
            mbedtls_ssl_conf_read_timeout(m_pConf, m_ReadTimeoutMs);
        }

        // Set ALPN if configured
        if (!m_ALPNProtos.empty())
        {
            m_ALPNPtrs.clear();
            for (const auto& proto : m_ALPNProtos)
            {
                m_ALPNPtrs.push_back(proto.c_str());
            }
            m_ALPNPtrs.push_back(nullptr); // Null terminator

            ret = mbedtls_ssl_conf_alpn_protocols(m_pConf, m_ALPNPtrs.data());
            if (ret != 0)
            {
                CleanupTLS();
                return MapMbedError(ret);
            }
        }

        // Set custom verify callback if provided
        if (m_VerifyCallback)
        {
            mbedtls_ssl_conf_verify(m_pConf, &TLSSocket::VerifyCert, this);
        }

        // Apply config to SSL context
        ret = mbedtls_ssl_setup(m_pSSL, m_pConf);
        if (ret != 0)
        {
            CleanupTLS();
            return MapMbedError(ret);
        }

        // Set SNI hostname (required for Cloudflare Tunnel)
        if (!m_Hostname.empty())
        {
            ret = mbedtls_ssl_set_hostname(m_pSSL, m_Hostname.c_str());
            if (ret != 0)
            {
                CleanupTLS();
                return MapMbedError(ret);
            }
        }

        // Set BIO callbacks — bridge mbedTLS to our Socket layer
        mbedtls_ssl_set_bio(m_pSSL, this,
                            &TLSSocket::BioSend,
                            &TLSSocket::BioRecv,
                            (m_ReadTimeoutMs > 0) ? &TLSSocket::BioRecvTimeout : nullptr);

        m_TLSInitialized = true;
        return SocketResult::OK;
    }

    void TLSSocket::CleanupTLS()
    {
        if (m_pSSL)     { mbedtls_ssl_free(m_pSSL);        delete m_pSSL;     m_pSSL = nullptr; }
        if (m_pConf)    { mbedtls_ssl_config_free(m_pConf); delete m_pConf;    m_pConf = nullptr; }
        if (m_pCACert)  { mbedtls_x509_crt_free(m_pCACert); delete m_pCACert;  m_pCACert = nullptr; }
        if (m_pOwnCert) { mbedtls_x509_crt_free(m_pOwnCert); delete m_pOwnCert; m_pOwnCert = nullptr; }
        if (m_pOwnKey)  { mbedtls_pk_free(m_pOwnKey);      delete m_pOwnKey;  m_pOwnKey = nullptr; }
        if (m_pDrbg)    { mbedtls_ctr_drbg_free(m_pDrbg);  delete m_pDrbg;    m_pDrbg = nullptr; }
        if (m_pEntropy) { mbedtls_entropy_free(m_pEntropy); delete m_pEntropy; m_pEntropy = nullptr; }

        m_TLSInitialized = false;
        m_HandshakeDone = false;
    }

    // ═════════════════════════════════════════════════════════════════════════
    // Certificate configuration
    // ═════════════════════════════════════════════════════════════════════════

    SocketResult TLSSocket::SetCACert(const void* certData, size_t certSize)
    {
        if (!m_pCACert)
        {
            m_pCACert = new mbedtls_x509_crt;
            mbedtls_x509_crt_init(m_pCACert);
        }

        int ret = mbedtls_x509_crt_parse(m_pCACert,
            static_cast<const unsigned char*>(certData), certSize);
        if (ret != 0)
        {
            return MapMbedError(ret);
        }
        return SocketResult::OK;
    }

    SocketResult TLSSocket::SetCACertFile(const std::string& path)
    {
        if (!m_pCACert)
        {
            m_pCACert = new mbedtls_x509_crt;
            mbedtls_x509_crt_init(m_pCACert);
        }

        int ret = mbedtls_x509_crt_parse_file(m_pCACert, path.c_str());
        if (ret != 0)
        {
            return MapMbedError(ret);
        }
        return SocketResult::OK;
    }

    SocketResult TLSSocket::SetOwnCert(const void* certData, size_t certSize,
                                        const void* keyData, size_t keySize,
                                        const char* keyPassword)
    {
        if (!m_pOwnCert)
        {
            m_pOwnCert = new mbedtls_x509_crt;
            mbedtls_x509_crt_init(m_pOwnCert);
        }
        if (!m_pOwnKey)
        {
            m_pOwnKey = new mbedtls_pk_context;
            mbedtls_pk_init(m_pOwnKey);
        }

        int ret = mbedtls_x509_crt_parse(m_pOwnCert,
            static_cast<const unsigned char*>(certData), certSize);
        if (ret != 0)
        {
            return MapMbedError(ret);
        }

        size_t pwdLen = keyPassword ? std::strlen(keyPassword) : 0;

        // mbedtls 3.x uses a different pk_parse_key signature with RNG
        ret = mbedtls_pk_parse_key(m_pOwnKey,
            static_cast<const unsigned char*>(keyData), keySize,
            reinterpret_cast<const unsigned char*>(keyPassword), pwdLen,
            mbedtls_ctr_drbg_random, m_pDrbg);
        if (ret != 0)
        {
            return MapMbedError(ret);
        }

        return SocketResult::OK;
    }

    SocketResult TLSSocket::SetOwnCertFiles(const std::string& certPath,
                                             const std::string& keyPath,
                                             const char* keyPassword)
    {
        if (!m_pOwnCert)
        {
            m_pOwnCert = new mbedtls_x509_crt;
            mbedtls_x509_crt_init(m_pOwnCert);
        }
        if (!m_pOwnKey)
        {
            m_pOwnKey = new mbedtls_pk_context;
            mbedtls_pk_init(m_pOwnKey);
        }

        int ret = mbedtls_x509_crt_parse_file(m_pOwnCert, certPath.c_str());
        if (ret != 0)
        {
            return MapMbedError(ret);
        }

        ret = mbedtls_pk_parse_keyfile(m_pOwnKey, keyPath.c_str(),
                                        keyPassword,
                                        mbedtls_ctr_drbg_random, m_pDrbg);
        if (ret != 0)
        {
            return MapMbedError(ret);
        }

        return SocketResult::OK;
    }

    void TLSSocket::SetVerifyCallback(TLSVerifyCallback callback)
    {
        m_VerifyCallback = std::move(callback);
    }

    void TLSSocket::SetVerifyMode(bool required)
    {
        m_VerifyRequired = required;
    }

    // ═════════════════════════════════════════════════════════════════════════
    // TLS options
    // ═════════════════════════════════════════════════════════════════════════

    void TLSSocket::SetHostname(const std::string& hostname)
    {
        m_Hostname = hostname;
    }

    void TLSSocket::SetALPN(const std::vector<std::string>& protocols)
    {
        m_ALPNProtos = protocols;
    }

    void TLSSocket::SetMinVersion(int major, int minor)
    {
        m_MinMajor = major;
        m_MinMinor = minor;
    }

    void TLSSocket::SetMaxVersion(int major, int minor)
    {
        m_MaxMajor = major;
        m_MaxMinor = minor;
    }

    void TLSSocket::SetReadTimeout(uint32_t timeoutMs)
    {
        m_ReadTimeoutMs = timeoutMs;
    }

    // ═════════════════════════════════════════════════════════════════════════
    // Connection
    // ═════════════════════════════════════════════════════════════════════════

    SocketResult TLSSocket::Connect(const std::string& host, uint16_t port)
    {
        if (!m_TCP) return SocketResult::SOCKET_NOT_OPEN;

        // Set hostname for SNI before TLS init
        if (m_Hostname.empty())
        {
            m_Hostname = host;
        }

        // TCP connect first
        SocketResult result = m_TCP->Connect(host, port);
        if (result != SocketResult::OK)
        {
            return result;
        }

        // Then TLS handshake
        return Handshake();
    }

    SocketResult TLSSocket::Connect(const Address& address)
    {
        if (!m_TCP) return SocketResult::SOCKET_NOT_OPEN;

        SocketResult result = m_TCP->Connect(address);
        if (result != SocketResult::OK)
        {
            return result;
        }

        return Handshake();
    }

    SocketResult TLSSocket::Bind(const std::string& host, uint16_t port)
    {
        if (!m_TCP) return SocketResult::SOCKET_NOT_OPEN;
        return m_TCP->Bind(host, port);
    }

    SocketResult TLSSocket::Listen(int backlog)
    {
        if (!m_TCP) return SocketResult::SOCKET_NOT_OPEN;
        return m_TCP->Listen(backlog);
    }

    SocketResult TLSSocket::Accept(TLSSocket::Ptr& clientSocket)
    {
        if (!m_TCP) return SocketResult::SOCKET_NOT_OPEN;

        TCPSocket::Ptr clientTCP;
        SocketResult result = m_TCP->Accept(clientTCP);
        if (result != SocketResult::OK)
        {
            return result;
        }

        // Create a new TLSSocket wrapping the accepted TCP connection
        auto tlsClient = std::make_shared<TLSSocket>(clientTCP, Role::Server);

        // Copy certificate configuration from the server socket
        // The accepted socket needs the same certs for its own handshake
        if (m_pCACert)
        {
            // Re-parse would be needed for a deep copy; for server accept,
            // we share the config by re-initializing with the same files.
            // In practice, the server TLSSocket should set certs on the
            // accepted socket before calling Handshake().
        }

        clientSocket = std::move(tlsClient);
        return SocketResult::OK;
    }

    SocketResult TLSSocket::Handshake()
    {
        // Initialize TLS context if not already done
        SocketResult result = InitTLS();
        if (result != SocketResult::OK)
        {
            return result;
        }

        // Set own cert + key on the config if loaded
        if (m_pOwnCert && m_pOwnKey)
        {
            int ret = mbedtls_ssl_conf_own_cert(m_pConf, m_pOwnCert, m_pOwnKey);
            if (ret != 0)
            {
                return MapMbedError(ret);
            }
        }

        // Perform TLS handshake (may require multiple round-trips)
        int ret;
        do
        {
            ret = mbedtls_ssl_handshake(m_pSSL);
        }
        while (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE);

        if (ret != 0)
        {
            return MapMbedError(ret);
        }

        // Verify peer certificate result
        uint32_t verifyFlags = mbedtls_ssl_get_verify_result(m_pSSL);
        if (m_VerifyRequired && verifyFlags != 0)
        {
            return SocketResult::ACCESS_DENIED;
        }

        m_HandshakeDone = true;
        return SocketResult::OK;
    }

    SocketResult TLSSocket::Close()
    {
        if (m_HandshakeDone && m_pSSL)
        {
            // Send close_notify alert
            int ret;
            do
            {
                ret = mbedtls_ssl_close_notify(m_pSSL);
            }
            while (ret == MBEDTLS_ERR_SSL_WANT_WRITE);

            m_HandshakeDone = false;
        }

        if (m_TCP)
        {
            m_TCP->Close();
        }

        return SocketResult::OK;
    }

    // ═════════════════════════════════════════════════════════════════════════
    // Data transfer
    // ═════════════════════════════════════════════════════════════════════════

    SocketResult TLSSocket::Send(const void* buf, size_t size, size_t* bytesSent)
    {
        if (bytesSent) *bytesSent = 0;
        if (!m_HandshakeDone || !m_pSSL) return SocketResult::SOCKET_NOT_CONNECTED;
        if (buf == nullptr || size == 0) return SocketResult::INVALID_ARG;

        int ret;
        do
        {
            ret = mbedtls_ssl_write(m_pSSL,
                static_cast<const unsigned char*>(buf), size);
        }
        while (ret == MBEDTLS_ERR_SSL_WANT_WRITE);

        if (ret < 0)
        {
            return MapMbedError(ret);
        }

        if (bytesSent) *bytesSent = static_cast<size_t>(ret);
        return SocketResult::OK;
    }

    SocketResult TLSSocket::SendAll(const void* buf, size_t size)
    {
        const uint8_t* ptr = static_cast<const uint8_t*>(buf);
        size_t remaining = size;

        while (remaining > 0)
        {
            size_t sent = 0;
            SocketResult result = Send(ptr, remaining, &sent);
            if (result != SocketResult::OK)
            {
                return result;
            }
            if (sent == 0)
            {
                return SocketResult::CONNECTION_TIMEOUT;
            }
            ptr += sent;
            remaining -= sent;
        }

        return SocketResult::OK;
    }

    SocketResult TLSSocket::Receive(void* buf, size_t size, size_t* bytesReceived)
    {
        if (bytesReceived) *bytesReceived = 0;
        if (!m_HandshakeDone || !m_pSSL) return SocketResult::SOCKET_NOT_CONNECTED;
        if (buf == nullptr || size == 0) return SocketResult::INVALID_ARG;

        int ret;
        do
        {
            ret = mbedtls_ssl_read(m_pSSL,
                static_cast<unsigned char*>(buf), size);
        }
        while (ret == MBEDTLS_ERR_SSL_WANT_READ);

        if (ret == 0)
        {
            return SocketResult::CONNECTION_CLOSED;
        }
        if (ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)
        {
            return SocketResult::CONNECTION_CLOSED;
        }
        if (ret < 0)
        {
            return MapMbedError(ret);
        }

        if (bytesReceived) *bytesReceived = static_cast<size_t>(ret);
        return SocketResult::OK;
    }

    SocketResult TLSSocket::ReceiveLine(std::string& line, size_t maxLen)
    {
        line.clear();
        line.reserve(256);

        unsigned char ch = 0;
        while (line.size() < maxLen)
        {
            size_t received = 0;
            SocketResult result = Receive(&ch, 1, &received);
            if (result != SocketResult::OK)
            {
                return result;
            }

            if (ch == '\n')
            {
                if (!line.empty() && line.back() == '\r')
                {
                    line.pop_back();
                }
                return SocketResult::OK;
            }

            line.push_back(static_cast<char>(ch));
        }

        return SocketResult::OK;
    }

    // ═════════════════════════════════════════════════════════════════════════
    // Status queries
    // ═════════════════════════════════════════════════════════════════════════

    std::string TLSSocket::GetProtocolVersion() const
    {
        if (!m_HandshakeDone || !m_pSSL) return "";
        return mbedtls_ssl_get_version(m_pSSL);
    }

    std::string TLSSocket::GetCipherSuite() const
    {
        if (!m_HandshakeDone || !m_pSSL) return "";
        return mbedtls_ssl_get_ciphersuite(m_pSSL);
    }

    std::string TLSSocket::GetNegotiatedALPN() const
    {
        if (!m_HandshakeDone || !m_pSSL) return "";
        const char* alpn = mbedtls_ssl_get_alpn_protocol(m_pSSL);
        return alpn ? alpn : "";
    }

    std::string TLSSocket::GetPeerCN() const
    {
        if (!m_HandshakeDone || !m_pSSL) return "";

        const mbedtls_x509_crt* peer = mbedtls_ssl_get_peer_cert(m_pSSL);
        if (!peer) return "";

        // Extract CN from subject
        char buf[256] = {};
        int ret = mbedtls_x509_dn_gets(buf, sizeof(buf), &peer->subject);
        if (ret < 0) return "";

        // Parse "CN=..." from the DN string
        std::string dn(buf);
        auto pos = dn.find("CN=");
        if (pos == std::string::npos) return dn;

        std::string cn = dn.substr(pos + 3);
        auto comma = cn.find(',');
        if (comma != std::string::npos)
        {
            cn = cn.substr(0, comma);
        }
        return cn;
    }

    Socket::NativeHandle TLSSocket::GetNativeHandle() const
    {
        if (!m_TCP) return INVALID_SOCKET;
        return m_TCP->GetNativeHandle();
    }

    // ═════════════════════════════════════════════════════════════════════════
    // mbedTLS BIO callbacks — bridge to our Socket layer
    // ═════════════════════════════════════════════════════════════════════════

    int TLSSocket::BioSend(void* ctx, const unsigned char* buf, size_t len)
    {
        auto* self = static_cast<TLSSocket*>(ctx);
        if (!self->m_TCP) return MBEDTLS_ERR_NET_SEND_FAILED;

        size_t sent = 0;
        SocketResult result = self->m_TCP->Send(buf, len, &sent);

        if (result == SocketResult::SOCKET_WOULD_BLOCK)
        {
            return MBEDTLS_ERR_SSL_WANT_WRITE;
        }
        if (result != SocketResult::OK)
        {
            return MBEDTLS_ERR_NET_SEND_FAILED;
        }

        return static_cast<int>(sent);
    }

    int TLSSocket::BioRecv(void* ctx, unsigned char* buf, size_t len)
    {
        auto* self = static_cast<TLSSocket*>(ctx);
        if (!self->m_TCP) return MBEDTLS_ERR_NET_RECV_FAILED;

        size_t received = 0;
        SocketResult result = self->m_TCP->Receive(buf, len, &received);

        if (result == SocketResult::SOCKET_WOULD_BLOCK)
        {
            return MBEDTLS_ERR_SSL_WANT_READ;
        }
        if (result == SocketResult::CONNECTION_CLOSED)
        {
            return 0; // EOF
        }
        if (result != SocketResult::OK)
        {
            return MBEDTLS_ERR_NET_RECV_FAILED;
        }

        return static_cast<int>(received);
    }

    int TLSSocket::BioRecvTimeout(void* ctx, unsigned char* buf, size_t len, uint32_t timeout)
    {
        auto* self = static_cast<TLSSocket*>(ctx);
        if (!self->m_TCP) return MBEDTLS_ERR_NET_RECV_FAILED;

        // Use select() for timeout
        Socket::NativeHandle fd = self->m_TCP->GetNativeHandle();
        if (fd == INVALID_SOCKET) return MBEDTLS_ERR_NET_RECV_FAILED;

        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(fd, &readfds);

        struct timeval tv = {};
        tv.tv_sec  = static_cast<long>(timeout / 1000);
        tv.tv_usec = static_cast<long>((timeout % 1000) * 1000);

        int ready = ::select(static_cast<int>(fd) + 1, &readfds, nullptr, nullptr, &tv);
        if (ready == 0)
        {
            return MBEDTLS_ERR_SSL_TIMEOUT;
        }
        if (ready < 0)
        {
            return MBEDTLS_ERR_NET_RECV_FAILED;
        }

        // Data available — do the actual read
        return BioRecv(ctx, buf, len);
    }

    // ═════════════════════════════════════════════════════════════════════════
    // Certificate verification callback
    // ═════════════════════════════════════════════════════════════════════════

    int TLSSocket::VerifyCert(void* ctx, mbedtls_x509_crt* crt, int depth, uint32_t* flags)
    {
        auto* self = static_cast<TLSSocket*>(ctx);
        if (!self->m_VerifyCallback) return 0; // No custom callback, use default

        TLSVerifyResult result;
        result.verified = (*flags == 0);
        result.flags = *flags;

        // Extract CN from subject
        char buf[256] = {};
        if (mbedtls_x509_dn_gets(buf, sizeof(buf), &crt->subject) > 0)
        {
            result.peerCN = buf;
        }

        std::memset(buf, 0, sizeof(buf));
        if (mbedtls_x509_dn_gets(buf, sizeof(buf), &crt->issuer) > 0)
        {
            result.issuerCN = buf;
        }

        // Call user callback
        if (self->m_VerifyCallback(result))
        {
            *flags = 0; // User accepted — clear all flags
            return 0;
        }

        // User rejected
        return MBEDTLS_ERR_X509_CERT_VERIFY_FAILED;
    }

    // ═════════════════════════════════════════════════════════════════════════
    // Error mapping — mbedTLS error codes to SocketResult
    // ═════════════════════════════════════════════════════════════════════════

    SocketResult TLSSocket::MapMbedError(int mbedError)
    {
        // mbedTLS errors are negative
        switch (mbedError)
        {
        case 0:
            return SocketResult::OK;

        case MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY:
            return SocketResult::CONNECTION_CLOSED;

        case MBEDTLS_ERR_NET_CONN_RESET:
        case MBEDTLS_ERR_SSL_SESSION_TICKET_EXPIRED:
            return SocketResult::CONNECTION_RESET;

        case MBEDTLS_ERR_SSL_TIMEOUT:
            return SocketResult::CONNECTION_TIMEOUT;

        case MBEDTLS_ERR_NET_SEND_FAILED:
        case MBEDTLS_ERR_NET_RECV_FAILED:
            return SocketResult::NETWORK_DOWN;

        case MBEDTLS_ERR_SSL_WANT_READ:
        case MBEDTLS_ERR_SSL_WANT_WRITE:
            return SocketResult::SOCKET_WOULD_BLOCK;

        case MBEDTLS_ERR_X509_CERT_VERIFY_FAILED:
        case MBEDTLS_ERR_SSL_CA_CHAIN_REQUIRED:
            return SocketResult::ACCESS_DENIED;

        case MBEDTLS_ERR_SSL_BAD_INPUT_DATA:
        case MBEDTLS_ERR_SSL_INVALID_MAC:
        case MBEDTLS_ERR_SSL_INVALID_RECORD:
            return SocketResult::INVALID_ARG;

        case MBEDTLS_ERR_SSL_ALLOC_FAILED:
            return SocketResult::NO_BUFFER_SPACE;

        case MBEDTLS_ERR_SSL_FEATURE_UNAVAILABLE:
            return SocketResult::OPERATION_NOT_SUPPORTED;

        default:
            return SocketResult::UNKNOWN_ERROR;
        }
    }

} // namespace nsdk::net

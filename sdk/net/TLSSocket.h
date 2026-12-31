/*
 * NimbusStream SDK — TLS Socket (mbedTLS)
 * Namespace: nsdk::net
 *
 * TLS-wrapped TCP socket using Mbed TLS (https://github.com/Mbed-TLS/mbedtls).
 * Provides HTTPS client/server capability for the embedded HTTP server and
 * REST API endpoints used by the signaling layer.
 *
 * AMD's streaming SDK uses mbedTLS for AES encryption in their transport
 * layer. We extend this to full TLS for:
 *   - HTTPS signaling behind Cloudflare Tunnel / OCI load balancers
 *   - Secure WebSocket upgrade (wss://)
 *   - Certificate-based mutual authentication (mTLS) for host-to-orchestrator
 *
 * Design decisions:
 *   - mbedTLS (not OpenSSL) — matches AMD's dependency, smaller footprint,
 *     easier cross-compilation for embedded/Android targets
 *   - Wraps TCPSocket — TLS is a stream protocol, always over TCP
 *   - Supports both client and server modes
 *   - SNI (Server Name Indication) for Cloudflare compatibility
 *   - ALPN negotiation for HTTP/2 upgrade path
 *   - Certificate pinning for OCI internal services
 *
 * Thread safety: Each TLSSocket instance is NOT thread-safe.
 *   Use one per connection (standard socket pattern).
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "TCPSocket.h"

#include <string>
#include <vector>
#include <functional>

// Forward-declare mbedTLS types to avoid header pollution
struct mbedtls_ssl_context;
struct mbedtls_ssl_config;
struct mbedtls_x509_crt;
struct mbedtls_pk_context;
struct mbedtls_ctr_drbg_context;
struct mbedtls_entropy_context;

namespace nsdk::net
{
    /// TLS verification result passed to the verification callback.
    struct TLSVerifyResult
    {
        bool        verified = false;   // true if chain is valid
        uint32_t    flags    = 0;       // mbedtls verification flags
        std::string peerCN;             // Peer common name
        std::string issuerCN;           // Issuer common name
    };

    /// Optional user callback for custom certificate verification.
    using TLSVerifyCallback = std::function<bool(const TLSVerifyResult& result)>;

    class TLSSocket
    {
    public:
        typedef std::shared_ptr<TLSSocket> Ptr;

        /// TLS role: client initiates handshake, server responds.
        enum class Role
        {
            Client,
            Server
        };

        // ── Construction ─────────────────────────────────────────────────

        /// Create a TLS socket wrapping a new TCP connection.
        explicit TLSSocket(Role role = Role::Client,
                           AddressFamily family = AddressFamily::IPv4);

        /// Create a TLS socket wrapping an existing connected TCP socket.
        /// Takes ownership of the TCP socket.
        explicit TLSSocket(TCPSocket::Ptr tcpSocket, Role role = Role::Client);

        ~TLSSocket();

        // Non-copyable
        TLSSocket(const TLSSocket&) = delete;
        TLSSocket& operator=(const TLSSocket&) = delete;

        // ── Certificate configuration (call before Connect/Accept) ───────

        /// Load CA certificate(s) for peer verification.
        /// PEM or DER format. Can be called multiple times to add CAs.
        SocketResult SetCACert(const void* certData, size_t certSize);

        /// Load CA certificate from a PEM file path.
        SocketResult SetCACertFile(const std::string& path);

        /// Load own certificate chain (for server mode or mTLS client).
        SocketResult SetOwnCert(const void* certData, size_t certSize,
                                const void* keyData, size_t keySize,
                                const char* keyPassword = nullptr);

        /// Load own certificate and key from PEM file paths.
        SocketResult SetOwnCertFiles(const std::string& certPath,
                                     const std::string& keyPath,
                                     const char* keyPassword = nullptr);

        /// Set custom certificate verification callback.
        void SetVerifyCallback(TLSVerifyCallback callback);

        /// Set whether to verify the peer certificate.
        /// Default: required for client, optional for server.
        void SetVerifyMode(bool required);

        // ── TLS options (call before Connect/Accept) ─────────────────────

        /// Set SNI hostname for client mode (required for Cloudflare Tunnel).
        void SetHostname(const std::string& hostname);

        /// Set ALPN protocols (e.g., {"h2", "http/1.1"}).
        void SetALPN(const std::vector<std::string>& protocols);

        /// Set minimum TLS version. Default: TLS 1.2.
        void SetMinVersion(int major, int minor);

        /// Set maximum TLS version. Default: TLS 1.3.
        void SetMaxVersion(int major, int minor);

        /// Set read timeout in milliseconds. 0 = no timeout.
        void SetReadTimeout(uint32_t timeoutMs);

        // ── Connection ───────────────────────────────────────────────────

        /// Connect to a remote host and perform TLS handshake (client mode).
        SocketResult Connect(const std::string& host, uint16_t port);

        /// Connect to an address and perform TLS handshake (client mode).
        SocketResult Connect(const Address& address);

        /// Bind and listen for incoming connections (server mode).
        SocketResult Bind(const std::string& host, uint16_t port);
        SocketResult Listen(int backlog = SOMAXCONN);

        /// Accept an incoming connection and perform TLS handshake (server mode).
        /// Returns a new TLSSocket for the accepted connection.
        SocketResult Accept(TLSSocket::Ptr& clientSocket);

        /// Perform TLS handshake on an already-connected TCP socket.
        /// Used after Accept() or when wrapping an existing connection.
        SocketResult Handshake();

        /// Close the TLS session and underlying TCP socket.
        SocketResult Close();

        // ── Data transfer ────────────────────────────────────────────────

        /// Send data over the TLS connection.
        SocketResult Send(const void* buf, size_t size, size_t* bytesSent = nullptr);

        /// Send all data (loops until complete or error).
        SocketResult SendAll(const void* buf, size_t size);

        /// Receive data from the TLS connection.
        SocketResult Receive(void* buf, size_t size, size_t* bytesReceived = nullptr);

        /// Receive a line terminated by \r\n or \n.
        SocketResult ReceiveLine(std::string& line, size_t maxLen = 4096);

        // ── Status ───────────────────────────────────────────────────────

        /// Check if the TLS handshake has completed successfully.
        bool IsHandshakeComplete() const noexcept { return m_HandshakeDone; }

        /// Get the negotiated TLS protocol version string (e.g., "TLSv1.3").
        std::string GetProtocolVersion() const;

        /// Get the negotiated cipher suite name.
        std::string GetCipherSuite() const;

        /// Get the negotiated ALPN protocol (empty if none).
        std::string GetNegotiatedALPN() const;

        /// Get the peer certificate common name (after handshake).
        std::string GetPeerCN() const;

        /// Get the underlying TCP socket (for polling, native handle, etc.).
        TCPSocket::Ptr GetTCPSocket() const { return m_TCP; }

        /// Get the underlying native socket handle.
        Socket::NativeHandle GetNativeHandle() const;

    private:
        // ── Internal helpers ─────────────────────────────────────────────
        SocketResult InitTLS();
        void CleanupTLS();

        /// mbedTLS BIO callbacks — bridge mbedTLS to our Socket layer
        static int BioSend(void* ctx, const unsigned char* buf, size_t len);
        static int BioRecv(void* ctx, unsigned char* buf, size_t len);
        static int BioRecvTimeout(void* ctx, unsigned char* buf, size_t len, uint32_t timeout);

        /// mbedTLS verify callback
        static int VerifyCert(void* ctx, mbedtls_x509_crt* crt, int depth, uint32_t* flags);

        /// Map mbedTLS error to SocketResult
        static SocketResult MapMbedError(int mbedError);

        // ── Members ──────────────────────────────────────────────────────
        TCPSocket::Ptr  m_TCP;
        Role            m_Role;

        // mbedTLS contexts (opaque pointers)
        mbedtls_ssl_context*      m_pSSL       = nullptr;
        mbedtls_ssl_config*       m_pConf      = nullptr;
        mbedtls_x509_crt*         m_pCACert    = nullptr;
        mbedtls_x509_crt*         m_pOwnCert   = nullptr;
        mbedtls_pk_context*       m_pOwnKey    = nullptr;
        mbedtls_ctr_drbg_context* m_pDrbg      = nullptr;
        mbedtls_entropy_context*  m_pEntropy   = nullptr;

        // Configuration state
        std::string             m_Hostname;
        std::vector<std::string> m_ALPNProtos;
        std::vector<const char*> m_ALPNPtrs;    // Null-terminated array for mbedTLS
        TLSVerifyCallback       m_VerifyCallback;
        bool                    m_VerifyRequired = true;
        bool                    m_HandshakeDone  = false;
        bool                    m_TLSInitialized = false;
        uint32_t                m_ReadTimeoutMs  = 0;
        int                     m_MinMajor = 3, m_MinMinor = 3; // TLS 1.2
        int                     m_MaxMajor = 3, m_MaxMinor = 4; // TLS 1.3
    };

} // namespace nsdk::net

/*
 * NimbusStream SDK — Socket Base Class
 * AMD ref: sdk/net/Socket.h (ssdk::net::Socket)
 * Namespace: nsdk::net
 *
 * Cross-platform socket abstraction wrapping BSD sockets (Linux) and
 * Winsock2 (Windows). Provides IPv4/IPv6 address types, error mapping,
 * and basic send/recv/bind/connect operations.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <WS2tcpip.h>
    #pragma comment(lib, "ws2_32.lib")
#else
    #include <sys/socket.h>
    #include <netinet/in.h>
    #include <netinet/ip.h>
    #include <arpa/inet.h>
    #include <netdb.h>
    #include <unistd.h>
    #include <errno.h>
    #ifdef __linux__
        #include <sys/un.h>
    #endif
    typedef int SOCKET;
    #define INVALID_SOCKET (-1)
#endif

#include "Initializer.h"

#include <memory>
#include <set>
#include <string>
#include <cstdint>
#include <cstring>

namespace nsdk::net
{
    // ─────────────────────────────────────────────────────────────────────────
    // Socket result codes — maps to AMD's ssdk::net::Socket::Result
    // ─────────────────────────────────────────────────────────────────────────

    enum class SocketResult
    {
        OK,
        NOT_INITIALIZED,
        ADDRESS_FAMILY_NOT_SUPPORTED,
        PROTOCOL_NOT_SUPPORTED,
        OPERATION_NOT_SUPPORTED,
        SOCKET_TYPE_NOT_SUPPORTED,
        INVALID_ARG,
        INVALID_ADDRESS,
        BUSY,
        IN_USE,
        NETWORK_DOWN,
        NO_MORE_HANDLES,
        NO_BUFFER_SPACE,
        ACCESS_DENIED,
        SOCKET_NOT_OPEN,
        SOCKET_ALREADY_OPEN,
        SOCKET_NOT_CONNECTED,
        SOCKET_SHUTDOWN,
        SOCKET_WOULD_BLOCK,
        MESSAGE_TOO_BIG,
        DESTINATION_UNREACHABLE,
        CONNECTION_ABORTED,
        CONNECTION_RESET,
        CONNECTION_TIMEOUT,
        CONNECTION_CLOSED,
        CONNECTION_REFUSED,
        END_OF_PIPE,
        UNKNOWN_ERROR
    };

    enum class AddressFamily
    {
        UNSPEC  = AF_UNSPEC,
#ifdef __linux__
        UNIX    = AF_UNIX,
#endif
        IPv4    = AF_INET,
        IPv6    = AF_INET6
    };

    enum class SocketType
    {
        STREAM   = SOCK_STREAM,
        DATAGRAM = SOCK_DGRAM
    };

    enum class SocketProtocol
    {
#ifdef __linux__
        UNIX = 0,
#endif
        TCP = IPPROTO_TCP,
        UDP = IPPROTO_UDP
    };

    // ─────────────────────────────────────────────────────────────────────────
    // Address — base socket address wrapper
    // ─────────────────────────────────────────────────────────────────────────

    class Address
    {
    public:
        typedef std::shared_ptr<Address>        Ptr;
        typedef std::shared_ptr<const Address>  CPtr;

        Address();
        Address(const Address& other);
        Address(const sockaddr& other);
        Address& operator=(const Address& other);

        bool operator==(const Address& other) const;
        bool operator<(const Address& other) const;
        inline bool operator!=(const Address& other) const { return !operator==(other); }

        AddressFamily GetAddressFamily() const;
        const sockaddr& ToSockAddr() const;
        sockaddr& ToSockAddr();
        size_t GetSize() const;
        virtual std::string GetAddressAsString() const;
        virtual Ptr Duplicate() const;

    protected:
        sockaddr_storage m_SockAddr = {};
    };

    // ─────────────────────────────────────────────────────────────────────────
    // IPv4Address — sockaddr_in wrapper
    // ─────────────────────────────────────────────────────────────────────────

    class IPv4Address : public Address
    {
    public:
        IPv4Address();
        IPv4Address(const std::string& host, uint16_t port);
        IPv4Address(const sockaddr& other);
        IPv4Address(const sockaddr_in& other);
        IPv4Address(const Address& other);

        uint16_t GetPort() const;
        void SetPort(uint16_t port);
        in_addr GetAddress() const;
        void SetAddress(const std::string& addr);
        void SetAddress(const in_addr& addr);

        std::string GetAddressAsString() const override;
        Ptr Duplicate() const override;

        const sockaddr_in& ToSockAddr_In() const;
        sockaddr_in& ToSockAddr_In();

#ifdef __linux__
        std::string GetInterfaceName() const;
#endif
    };

    // ─────────────────────────────────────────────────────────────────────────
    // Socket — cross-platform socket base
    // ─────────────────────────────────────────────────────────────────────────

    class Socket : protected Initializer
    {
    public:
        typedef std::shared_ptr<Socket> Ptr;

        // Compatibility aliases for AMD-style net::Socket::Result / net::Socket::Address
        using Result = SocketResult;
        using Address = ::nsdk::net::Address;
        using IPv4Address = ::nsdk::net::IPv4Address;

#ifdef _WIN32
        typedef SOCKET NativeHandle;
#else
        typedef int NativeHandle;
#endif
        typedef std::set<Socket::Ptr> Set;

    protected:
        Socket(AddressFamily family, SocketType type, SocketProtocol protocol);
        Socket(NativeHandle handle, Address::Ptr peerAddr,
               AddressFamily family, SocketType type, SocketProtocol protocol);

    public:
        virtual ~Socket();

        // Prevent copy
        Socket(const Socket&) = delete;
        Socket& operator=(const Socket&) = delete;

        bool operator==(const Socket& other) const;

        // ── Core operations ──────────────────────────────────────────────────

        virtual SocketResult Open();
        virtual SocketResult Close();

        virtual SocketResult Bind(const Address& address);
        virtual SocketResult Bind(const std::string& host, uint16_t port);

        virtual SocketResult Connect(const Address& address);
        virtual SocketResult Connect(const std::string& host, uint16_t port);

        virtual SocketResult Send(const void* buf, size_t size, size_t* bytesSent, int flags = 0);
        virtual SocketResult Receive(void* buf, size_t size, size_t* bytesReceived, int flags = 0);

        virtual SocketResult SetSocketOpt(int level, int option, const void* value, size_t valueSize);

        void SetTimeout(int seconds);
        int GetTimeout() const { return m_Timeout; }

        // ── Accessors ────────────────────────────────────────────────────────

        SocketType GetType() const noexcept { return m_SocketType; }
        AddressFamily GetAddressFamily() const noexcept { return m_AddrFamily; }
        SocketProtocol GetProtocol() const noexcept { return m_Protocol; }
        NativeHandle GetNativeHandle() const noexcept { return m_Socket; }
        Address::CPtr GetPeerAddress() const { return m_PeerAddress; }

        // ── Error helpers ────────────────────────────────────────────────────

        static SocketResult MapOSError(int osError);
        static int GetLastOSError();
        static const char* GetErrorString(SocketResult result);

    protected:
        NativeHandle    m_Socket        = INVALID_SOCKET;
        AddressFamily   m_AddrFamily    = AddressFamily::IPv4;
        SocketType      m_SocketType    = SocketType::STREAM;
        SocketProtocol  m_Protocol      = SocketProtocol::TCP;
        Address::Ptr    m_PeerAddress;
        int             m_Timeout       = 0;
    };

} // namespace nsdk::net

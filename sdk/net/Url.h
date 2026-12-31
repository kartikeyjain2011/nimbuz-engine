/*
 * NimbusStream SDK — URL Parser
 * AMD ref: sdk/net/Url.h (ssdk::net::Url)
 * Namespace: nsdk::net
 *
 * Parses protocol://host:port URL strings. Provides accessors for
 * each component and a static factory for URL construction.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <string>
#include <cstdint>

namespace nsdk::net
{
    class Url
    {
    public:
        enum class Result
        {
            OK,
            INVALID_URL,
            INVALID_PROTOCOL,
            INVALID_HOST,
            INVALID_PORT
        };

        Url();
        Url(const std::string& url, const std::string& defaultProtocol, uint16_t defaultPort);

        /// Parse a URL string with fallback defaults for missing components.
        Result Init(const std::string& url, const std::string& defaultProtocol, uint16_t defaultPort);

        /// Reconstruct the full URL string: protocol://host:port
        std::string GetUrl() const noexcept;

        /// Re-parse a URL string (no defaults — missing parts yield errors).
        Result SetUrl(const std::string& url);

        const std::string& GetProtocol() const noexcept { return m_Protocol; }
        void SetProtocol(const std::string& protocol) noexcept { m_Protocol = protocol; }

        const std::string& GetHost() const noexcept { return m_Host; }
        void SetHost(const std::string& host) noexcept { m_Host = host; }

        uint16_t GetPort() const noexcept { return m_Port; }
        void SetPort(uint16_t port) noexcept;

        const std::string& GetPortAsString() const noexcept { return m_PortStr; }

        bool operator==(const Url& rhs) const;
        bool operator!=(const Url& rhs) const;

        /// Build a URL string from individual components.
        static std::string CreateUrl(const std::string& protocol, const std::string& host, uint16_t port);

    private:
        Result FindProtocol(const std::string& url, const std::string& defaultProtocol, std::string* protocol) const;
        Result FindHost(const std::string& url, std::string* host) const;
        Result FindPort(const std::string& url, uint16_t defaultPort, std::string* portStr, uint16_t* port) const;

        std::string     m_Protocol;
        std::string     m_Host;
        std::string     m_PortStr;
        uint16_t        m_Port = 0;
    };

} // namespace nsdk::net

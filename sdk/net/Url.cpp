/*
 * NimbusStream SDK — URL Parser Implementation
 * AMD ref: sdk/net/Url.cpp (ssdk::net::Url)
 * Namespace: nsdk::net
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "Url.h"

#include <sstream>
#include <cctype>
#include <cstdlib>
#include <algorithm>

namespace nsdk::net
{
    static constexpr const char PROTOCOL_DELIM[]    = "://";
    static constexpr size_t     PROTOCOL_DELIM_LEN  = 3;
    static constexpr const char PORT_DELIM[]        = ":";

    // ─────────────────────────────────────────────────────────────────────────
    // Construction
    // ─────────────────────────────────────────────────────────────────────────

    Url::Url()
        : m_Port(0)
    {
    }

    Url::Url(const std::string& url, const std::string& defaultProtocol, uint16_t defaultPort)
    {
        Init(url, defaultProtocol, defaultPort);
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Init / SetUrl
    // ─────────────────────────────────────────────────────────────────────────

    Url::Result Url::Init(const std::string& url, const std::string& defaultProtocol, uint16_t defaultPort)
    {
        if (url.empty())
        {
            return Result::INVALID_URL;
        }

        Result result = FindProtocol(url, defaultProtocol, &m_Protocol);
        if (result != Result::OK)
        {
            return result;
        }

        result = FindPort(url, defaultPort, &m_PortStr, &m_Port);
        if (result != Result::OK)
        {
            return result;
        }

        result = FindHost(url, &m_Host);
        return result;
    }

    Url::Result Url::SetUrl(const std::string& url)
    {
        return Init(url, "", 0);
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Accessors
    // ─────────────────────────────────────────────────────────────────────────

    std::string Url::GetUrl() const noexcept
    {
        std::string url;
        url += m_Protocol;
        url += "://";
        url += m_Host;
        url += ":";
        url += m_PortStr;
        return url;
    }

    void Url::SetPort(uint16_t port) noexcept
    {
        m_Port = port;
        m_PortStr = std::to_string(port);
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Operators
    // ─────────────────────────────────────────────────────────────────────────

    bool Url::operator==(const Url& rhs) const
    {
        return m_Protocol == rhs.m_Protocol &&
               m_Host     == rhs.m_Host &&
               m_PortStr  == rhs.m_PortStr;
    }

    bool Url::operator!=(const Url& rhs) const
    {
        return !operator==(rhs);
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Static factory
    // ─────────────────────────────────────────────────────────────────────────

    std::string Url::CreateUrl(const std::string& protocol, const std::string& host, uint16_t port)
    {
        std::ostringstream oss;
        oss << protocol << "://" << host << ":" << port;
        return oss.str();
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Private parsers
    // ─────────────────────────────────────────────────────────────────────────

    Url::Result Url::FindProtocol(const std::string& url, const std::string& defaultProtocol, std::string* protocol) const
    {
        auto delimPos = url.find(PROTOCOL_DELIM);
        if (delimPos != std::string::npos)
        {
            protocol->assign(url, 0, delimPos);
        }
        else
        {
            protocol->assign(defaultProtocol);
        }

        // Normalize to uppercase
        std::transform(protocol->begin(), protocol->end(), protocol->begin(),
                       [](unsigned char c) { return static_cast<char>(std::toupper(c)); });

        return Result::OK;
    }

    Url::Result Url::FindPort(const std::string& url, uint16_t defaultPort, std::string* portStr, uint16_t* port) const
    {
        // Find the last colon that is NOT part of "://"
        auto colonPos = url.rfind(PORT_DELIM);
        if (colonPos != std::string::npos &&
            url.compare(colonPos, PROTOCOL_DELIM_LEN, PROTOCOL_DELIM) != 0)
        {
            // Make sure this colon is after the "://" delimiter (if present)
            auto protoEnd = url.find(PROTOCOL_DELIM);
            if (protoEnd != std::string::npos && colonPos <= protoEnd + PROTOCOL_DELIM_LEN - 1)
            {
                // This colon is part of "://", use default
                *port = defaultPort;
                *portStr = std::to_string(defaultPort);
                return Result::OK;
            }

            if (colonPos < url.length() - 1)
            {
                std::string candidate = url.substr(colonPos + 1);
                if (!candidate.empty())
                {
                    int numPort = std::atoi(candidate.c_str());
                    if (numPort > 0 && numPort <= 65535)
                    {
                        *port = static_cast<uint16_t>(numPort);
                        *portStr = candidate;
                        return Result::OK;
                    }
                    else
                    {
                        return Result::INVALID_PORT;
                    }
                }
            }
        }

        // No port found — use default
        *port = defaultPort;
        *portStr = std::to_string(defaultPort);
        return Result::OK;
    }

    Url::Result Url::FindHost(const std::string& url, std::string* host) const
    {
        // Find start: after "://" if present, else beginning
        size_t startPos = 0;
        auto delimPos = url.find(PROTOCOL_DELIM);
        if (delimPos != std::string::npos)
        {
            startPos = delimPos + PROTOCOL_DELIM_LEN;
        }

        // Find end: last colon that is a port separator
        size_t endPos = url.rfind(PORT_DELIM);
        if (endPos == std::string::npos || endPos <= startPos)
        {
            endPos = url.length();
        }
        else
        {
            // Verify the colon is not part of "://"
            if (delimPos != std::string::npos && endPos <= delimPos + PROTOCOL_DELIM_LEN - 1)
            {
                endPos = url.length();
            }
        }

        if (startPos >= url.length())
        {
            return Result::INVALID_HOST;
        }

        host->assign(url, startPos, endPos - startPos);

        // Wildcard host
        if (*host == "*")
        {
            return Result::OK;
        }

        // Validate: reject forbidden characters
        static const char forbidden[] = ",\"\'{}[]()<>!@#$%^&*";
        if (host->find_first_of(forbidden) != std::string::npos)
        {
            return Result::INVALID_HOST;
        }

        if (host->empty())
        {
            return Result::INVALID_HOST;
        }

        return Result::OK;
    }

} // namespace nsdk::net

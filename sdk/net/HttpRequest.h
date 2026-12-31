/*
 * NimbusStream SDK — HTTP Request Parser
 * AMD ref: sdk/net/ (HTTP handling in server samples)
 * Namespace: nsdk::net
 *
 * Parses HTTP/1.1 requests: method, path, headers, query params, body.
 * Used by the embedded HTTP server for REST API endpoints.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <string>
#include <unordered_map>
#include <cstdint>

namespace nsdk::net
{
    class HttpRequest
    {
    public:
        enum class Method
        {
            GET,
            POST,
            PUT,
            DELETE_,
            PATCH,
            OPTIONS,
            HEAD,
            UNKNOWN
        };

        HttpRequest() = default;

        /// Parse a raw HTTP request string. Returns false on malformed input.
        bool Parse(const std::string& raw);

        // ── Accessors ────────────────────────────────────────────────────────

        Method GetMethod() const noexcept { return m_Method; }
        const std::string& GetMethodString() const noexcept { return m_MethodStr; }
        const std::string& GetPath() const noexcept { return m_Path; }
        const std::string& GetVersion() const noexcept { return m_Version; }
        const std::string& GetBody() const noexcept { return m_Body; }

        /// Get a header value (case-insensitive key). Returns empty if not found.
        std::string GetHeader(const std::string& key) const;

        /// Get a query parameter. Returns empty if not found.
        std::string GetQueryParam(const std::string& key) const;

        /// Get Content-Length header value, or 0 if not present.
        size_t GetContentLength() const;

        /// Get Content-Type header value.
        std::string GetContentType() const;

        /// Check if the request has a specific header.
        bool HasHeader(const std::string& key) const;

        /// Get all headers.
        const std::unordered_map<std::string, std::string>& GetHeaders() const { return m_Headers; }

        /// Get all query parameters.
        const std::unordered_map<std::string, std::string>& GetQueryParams() const { return m_QueryParams; }

    private:
        bool ParseRequestLine(const std::string& line);
        void ParseHeaders(const std::string& headerBlock);
        void ParseQueryString(const std::string& query);
        static Method StringToMethod(const std::string& method);
        static std::string ToLower(const std::string& str);

        Method          m_Method    = Method::UNKNOWN;
        std::string     m_MethodStr;
        std::string     m_Path;
        std::string     m_Version;
        std::string     m_Body;
        std::unordered_map<std::string, std::string> m_Headers;
        std::unordered_map<std::string, std::string> m_QueryParams;
    };

} // namespace nsdk::net

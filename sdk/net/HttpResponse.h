/*
 * NimbusStream SDK — HTTP Response Builder
 * Namespace: nsdk::net
 *
 * Builds HTTP/1.1 responses with status code, headers, and body.
 * Supports JSON content type for REST API responses.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <string>
#include <unordered_map>
#include <cstdint>

namespace nsdk::net
{
    class HttpResponse
    {
    public:
        HttpResponse();
        explicit HttpResponse(uint16_t statusCode, const std::string& body = "");

        // ── Builder methods ──────────────────────────────────────────────────

        HttpResponse& SetStatus(uint16_t code);
        HttpResponse& SetHeader(const std::string& key, const std::string& value);
        HttpResponse& SetBody(const std::string& body);
        HttpResponse& SetJsonBody(const std::string& json);
        HttpResponse& SetContentType(const std::string& contentType);

        // ── Serialization ────────────────────────────────────────────────────

        /// Serialize to a complete HTTP/1.1 response string.
        std::string Serialize() const;

        // ── Convenience factories ────────────────────────────────────────────

        static HttpResponse OK(const std::string& body = "");
        static HttpResponse JSON(const std::string& json);
        static HttpResponse NotFound(const std::string& message = "Not Found");
        static HttpResponse BadRequest(const std::string& message = "Bad Request");
        static HttpResponse InternalError(const std::string& message = "Internal Server Error");
        static HttpResponse Unauthorized(const std::string& message = "Unauthorized");
        static HttpResponse NoContent();

        // ── Accessors ────────────────────────────────────────────────────────

        uint16_t GetStatusCode() const noexcept { return m_StatusCode; }
        const std::string& GetBody() const noexcept { return m_Body; }

    private:
        static const char* StatusCodeToReason(uint16_t code);

        uint16_t        m_StatusCode = 200;
        std::string     m_Body;
        std::unordered_map<std::string, std::string> m_Headers;
    };

} // namespace nsdk::net

/*
 * NimbusStream SDK — HTTP Response Builder (Implementation)
 * Namespace: nsdk::net
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "HttpResponse.h"

#include <sstream>

namespace nsdk::net
{
    HttpResponse::HttpResponse()
    {
        m_Headers["Server"] = "NimbusStream/1.0";
        m_Headers["Connection"] = "close";
    }

    HttpResponse::HttpResponse(uint16_t statusCode, const std::string& body)
        : m_StatusCode(statusCode)
        , m_Body(body)
    {
        m_Headers["Server"] = "NimbusStream/1.0";
        m_Headers["Connection"] = "close";
    }

    HttpResponse& HttpResponse::SetStatus(uint16_t code)
    {
        m_StatusCode = code;
        return *this;
    }

    HttpResponse& HttpResponse::SetHeader(const std::string& key, const std::string& value)
    {
        m_Headers[key] = value;
        return *this;
    }

    HttpResponse& HttpResponse::SetBody(const std::string& body)
    {
        m_Body = body;
        return *this;
    }

    HttpResponse& HttpResponse::SetJsonBody(const std::string& json)
    {
        m_Body = json;
        m_Headers["Content-Type"] = "application/json; charset=utf-8";
        return *this;
    }

    HttpResponse& HttpResponse::SetContentType(const std::string& contentType)
    {
        m_Headers["Content-Type"] = contentType;
        return *this;
    }

    std::string HttpResponse::Serialize() const
    {
        std::ostringstream oss;

        // Status line
        oss << "HTTP/1.1 " << m_StatusCode << " " << StatusCodeToReason(m_StatusCode) << "\r\n";

        // Content-Length (always include for proper framing)
        oss << "Content-Length: " << m_Body.size() << "\r\n";

        // Headers
        for (const auto& [key, value] : m_Headers)
        {
            oss << key << ": " << value << "\r\n";
        }

        // Blank line + body
        oss << "\r\n" << m_Body;

        return oss.str();
    }

    // ── Convenience factories ────────────────────────────────────────────────

    HttpResponse HttpResponse::OK(const std::string& body)
    {
        HttpResponse resp(200, body);
        if (!body.empty())
        {
            resp.SetContentType("text/plain; charset=utf-8");
        }
        return resp;
    }

    HttpResponse HttpResponse::JSON(const std::string& json)
    {
        HttpResponse resp(200);
        resp.SetJsonBody(json);
        return resp;
    }

    HttpResponse HttpResponse::NotFound(const std::string& message)
    {
        HttpResponse resp(404, message);
        resp.SetContentType("text/plain; charset=utf-8");
        return resp;
    }

    HttpResponse HttpResponse::BadRequest(const std::string& message)
    {
        HttpResponse resp(400, message);
        resp.SetContentType("text/plain; charset=utf-8");
        return resp;
    }

    HttpResponse HttpResponse::InternalError(const std::string& message)
    {
        HttpResponse resp(500, message);
        resp.SetContentType("text/plain; charset=utf-8");
        return resp;
    }

    HttpResponse HttpResponse::Unauthorized(const std::string& message)
    {
        HttpResponse resp(401, message);
        resp.SetContentType("text/plain; charset=utf-8");
        return resp;
    }

    HttpResponse HttpResponse::NoContent()
    {
        return HttpResponse(204);
    }

    const char* HttpResponse::StatusCodeToReason(uint16_t code)
    {
        switch (code)
        {
        case 200: return "OK";
        case 201: return "Created";
        case 204: return "No Content";
        case 301: return "Moved Permanently";
        case 302: return "Found";
        case 304: return "Not Modified";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 409: return "Conflict";
        case 413: return "Payload Too Large";
        case 429: return "Too Many Requests";
        case 500: return "Internal Server Error";
        case 502: return "Bad Gateway";
        case 503: return "Service Unavailable";
        default:  return "Unknown";
        }
    }

} // namespace nsdk::net

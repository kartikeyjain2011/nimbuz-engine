/*
 * NimbusStream SDK — HTTP Request Parser (Implementation)
 * Namespace: nsdk::net
 *
 * Parses HTTP/1.1 request line, headers, query params, and body.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "HttpRequest.h"

#include <sstream>
#include <algorithm>

namespace nsdk::net
{
    bool HttpRequest::Parse(const std::string& raw)
    {
        if (raw.empty()) return false;

        // Split headers from body at \r\n\r\n
        size_t headerEnd = raw.find("\r\n\r\n");
        std::string headerBlock;

        if (headerEnd != std::string::npos)
        {
            headerBlock = raw.substr(0, headerEnd);
            m_Body = raw.substr(headerEnd + 4);
        }
        else
        {
            headerBlock = raw;
            m_Body.clear();
        }

        // Parse request line (first line)
        size_t firstLineEnd = headerBlock.find("\r\n");
        if (firstLineEnd == std::string::npos)
        {
            firstLineEnd = headerBlock.length();
        }

        std::string requestLine = headerBlock.substr(0, firstLineEnd);
        if (!ParseRequestLine(requestLine))
        {
            return false;
        }

        // Parse remaining headers
        if (firstLineEnd + 2 < headerBlock.length())
        {
            ParseHeaders(headerBlock.substr(firstLineEnd + 2));
        }

        return true;
    }

    bool HttpRequest::ParseRequestLine(const std::string& line)
    {
        // Format: METHOD /path HTTP/1.1
        std::istringstream iss(line);
        if (!(iss >> m_MethodStr >> m_Path >> m_Version))
        {
            return false;
        }

        m_Method = StringToMethod(m_MethodStr);

        // Extract query string from path
        size_t queryPos = m_Path.find('?');
        if (queryPos != std::string::npos)
        {
            std::string query = m_Path.substr(queryPos + 1);
            m_Path = m_Path.substr(0, queryPos);
            ParseQueryString(query);
        }

        return true;
    }

    void HttpRequest::ParseHeaders(const std::string& headerBlock)
    {
        std::istringstream stream(headerBlock);
        std::string line;

        while (std::getline(stream, line))
        {
            // Remove trailing \r
            if (!line.empty() && line.back() == '\r')
            {
                line.pop_back();
            }

            if (line.empty()) continue;

            size_t colonPos = line.find(':');
            if (colonPos == std::string::npos) continue;

            std::string key = line.substr(0, colonPos);
            std::string value = line.substr(colonPos + 1);

            // Trim leading whitespace from value
            size_t valueStart = value.find_first_not_of(" \t");
            if (valueStart != std::string::npos)
            {
                value = value.substr(valueStart);
            }

            // Store with lowercase key for case-insensitive lookup
            m_Headers[ToLower(key)] = value;
        }
    }

    void HttpRequest::ParseQueryString(const std::string& query)
    {
        std::istringstream stream(query);
        std::string pair;

        while (std::getline(stream, pair, '&'))
        {
            size_t eqPos = pair.find('=');
            if (eqPos != std::string::npos)
            {
                m_QueryParams[pair.substr(0, eqPos)] = pair.substr(eqPos + 1);
            }
            else
            {
                m_QueryParams[pair] = "";
            }
        }
    }

    std::string HttpRequest::GetHeader(const std::string& key) const
    {
        auto it = m_Headers.find(ToLower(key));
        return (it != m_Headers.end()) ? it->second : "";
    }

    std::string HttpRequest::GetQueryParam(const std::string& key) const
    {
        auto it = m_QueryParams.find(key);
        return (it != m_QueryParams.end()) ? it->second : "";
    }

    size_t HttpRequest::GetContentLength() const
    {
        std::string val = GetHeader("content-length");
        if (val.empty()) return 0;
        try { return std::stoull(val); }
        catch (...) { return 0; }
    }

    std::string HttpRequest::GetContentType() const
    {
        return GetHeader("content-type");
    }

    bool HttpRequest::HasHeader(const std::string& key) const
    {
        return m_Headers.find(ToLower(key)) != m_Headers.end();
    }

    HttpRequest::Method HttpRequest::StringToMethod(const std::string& method)
    {
        if (method == "GET")     return Method::GET;
        if (method == "POST")    return Method::POST;
        if (method == "PUT")     return Method::PUT;
        if (method == "DELETE")  return Method::DELETE_;
        if (method == "PATCH")   return Method::PATCH;
        if (method == "OPTIONS") return Method::OPTIONS;
        if (method == "HEAD")    return Method::HEAD;
        return Method::UNKNOWN;
    }

    std::string HttpRequest::ToLower(const std::string& str)
    {
        std::string result = str;
        std::transform(result.begin(), result.end(), result.begin(),
                       [](unsigned char c) { return std::tolower(c); });
        return result;
    }

} // namespace nsdk::net

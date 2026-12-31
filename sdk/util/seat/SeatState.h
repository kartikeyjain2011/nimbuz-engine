/*
 * NimbusStream SDK — Game seat state contract
 *
 * The game seat (the signed shell that replaces Explorer in Cloud Gaming VMs)
 * runs as the standard game user; the stream server runs from the SYSTEM
 * service. The seat publishes its state in a small ASCII file the server
 * polls:
 *
 *   SESSION_ID=<session id from session.env>
 *   STATE=STARTING | LAUNCHER_OPEN | TITLE_RUNNING | TITLE_EXITED
 *
 * The server forwards each change to the client on the control DataChannel:
 *
 *   server -> client  0xCA [ver u8][state u8]                                3 B
 *
 * TITLE_EXITED is written only after the seat's exit grace period, so the
 * server treats it as final: it closes the seat and refuses reconnects.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace nsdk::util::seat
{
    enum class SeatState : uint8_t
    {
        UNKNOWN       = 0,
        STARTING      = 1,
        LAUNCHER_OPEN = 2,
        TITLE_RUNNING = 3,
        TITLE_EXITED  = 4,
    };

    inline constexpr uint8_t SERVICE_SEAT_STATE         = 0xCA;
    inline constexpr uint8_t SEAT_STATE_PROTOCOL_VERSION = 1;
    inline constexpr size_t  SEAT_STATE_MESSAGE_SIZE    = 3;

    // The seat writes a few dozen bytes; anything larger is not a seat file.
    inline constexpr size_t  SEAT_STATE_FILE_MAX_BYTES  = 4096;

    inline const char* SeatStateName(SeatState state) noexcept
    {
        switch (state)
        {
        case SeatState::STARTING:      return "STARTING";
        case SeatState::LAUNCHER_OPEN: return "LAUNCHER_OPEN";
        case SeatState::TITLE_RUNNING: return "TITLE_RUNNING";
        case SeatState::TITLE_EXITED:  return "TITLE_EXITED";
        default:                       return "UNKNOWN";
        }
    }

    inline SeatState SeatStateFromName(const std::string& name) noexcept
    {
        if (name == "STARTING")      return SeatState::STARTING;
        if (name == "LAUNCHER_OPEN") return SeatState::LAUNCHER_OPEN;
        if (name == "TITLE_RUNNING") return SeatState::TITLE_RUNNING;
        if (name == "TITLE_EXITED")  return SeatState::TITLE_EXITED;
        return SeatState::UNKNOWN;
    }

    namespace detail
    {
        inline std::string Trim(const std::string& value)
        {
            const char* ws = " \t\r\n";
            const auto b = value.find_first_not_of(ws);
            if (b == std::string::npos)
                return std::string();
            const auto e = value.find_last_not_of(ws);
            return value.substr(b, e - b + 1);
        }
    }

    // Returns UNKNOWN for anything malformed, oversized, or written for a
    // different session (a stale file must never close the current seat).
    // An empty expectedSessionId accepts any SESSION_ID, for un-orchestrated
    // development VMs.
    inline SeatState ParseSeatStateFile(const std::string& content,
                                        const std::string& expectedSessionId)
    {
        if (content.empty() || content.size() > SEAT_STATE_FILE_MAX_BYTES)
            return SeatState::UNKNOWN;

        std::string sessionId;
        std::string stateName;
        bool sawSession = false;
        bool sawState = false;

        size_t start = 0;
        while (start <= content.size())
        {
            size_t end = content.find('\n', start);
            if (end == std::string::npos)
                end = content.size();
            const std::string line = detail::Trim(content.substr(start, end - start));
            start = end + 1;
            if (line.empty())
                continue;

            const auto eq = line.find('=');
            if (eq == std::string::npos || eq == 0)
                return SeatState::UNKNOWN;
            const std::string key = detail::Trim(line.substr(0, eq));
            const std::string value = detail::Trim(line.substr(eq + 1));
            if (key == "SESSION_ID")
            {
                if (sawSession)
                    return SeatState::UNKNOWN;
                sawSession = true;
                sessionId = value;
            }
            else if (key == "STATE")
            {
                if (sawState)
                    return SeatState::UNKNOWN;
                sawState = true;
                stateName = value;
            }
            else
            {
                return SeatState::UNKNOWN;
            }
        }

        if (!sawState)
            return SeatState::UNKNOWN;
        if (!expectedSessionId.empty() && sessionId != expectedSessionId)
            return SeatState::UNKNOWN;
        return SeatStateFromName(stateName);
    }

    inline std::array<uint8_t, SEAT_STATE_MESSAGE_SIZE>
    BuildSeatStateMessage(SeatState state) noexcept
    {
        return { SERVICE_SEAT_STATE, SEAT_STATE_PROTOCOL_VERSION,
                 static_cast<uint8_t>(state) };
    }
}

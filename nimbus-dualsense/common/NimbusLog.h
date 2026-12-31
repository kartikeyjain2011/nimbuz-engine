#pragma once

#include <cstdarg>
#include <cstdio>

namespace nimbus::controller
{
    enum class LogLevel
    {
        Debug = 0,
        Info  = 1,
        Warn  = 2,
        Error = 3,
        Fatal = 4
    };

    inline LogLevel& GlobalLogLevel() noexcept
    {
        static LogLevel level = LogLevel::Info;
        return level;
    }

    inline void Log(LogLevel level, const char* fmt, ...) noexcept
    {
        if (level < GlobalLogLevel())
            return;
        const char* tag = "DEBUG";
        switch (level)
        {
        case LogLevel::Debug: tag = "DEBUG"; break;
        case LogLevel::Info:  tag = "INFO";  break;
        case LogLevel::Warn:  tag = "WARN";  break;
        case LogLevel::Error: tag = "ERROR"; break;
        case LogLevel::Fatal: tag = "FATAL"; break;
        }
        std::fputs("[", stderr);
        std::fputs(tag, stderr);
        std::fputs("] ", stderr);
        va_list args;
        va_start(args, fmt);
        std::vfprintf(stderr, fmt, args);
        va_end(args);
        std::fputc('\n', stderr);
    }
}

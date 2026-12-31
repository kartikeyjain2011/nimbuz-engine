/*
 * NimbusStream SDK — Production Logging via spdlog
 *
 * GFN uses spdlog 1.5.0 (MIT license) for all logging — confirmed via
 * NVIDIA GFN open-source licensing page.
 *
 * spdlog official features (from github.com/gabime/spdlog README):
 *   - Async mode: init_thread_pool(8192, 1) — 8192 queue, 1 backing thread
 *   - Overflow: overrun_oldest (drop old msgs) or block
 *   - Multi-sink: stderr + rotating file + syslog + custom
 *   - Rotating files: rotating_file_sink_mt(path, max_size, max_files)
 *   - Periodic flush: flush_every(chrono::seconds(3))
 *   - Backtrace: enable_backtrace(32), dump_backtrace() on error
 *   - Compile-time levels: SPDLOG_ACTIVE_LEVEL eliminates disabled levels
 *   - Benchmarks: 2.6M msg/sec async overrun, 585K msg/sec async block
 *
 * AMD equivalent: AMFTraceInfo/Error/Debug macros
 * NVIDIA equivalent: NvLog from Jetson Multimedia API
 *
 * Build:
 *   # CMake FetchContent (recommended):
 *   FetchContent_Declare(spdlog
 *     GIT_REPOSITORY https://github.com/gabime/spdlog.git
 *     GIT_TAG v1.14.1)
 *   FetchContent_MakeAvailable(spdlog)
 *   target_link_libraries(nsdk PRIVATE spdlog::spdlog)
 *
 *   # Or system package:
 *   # Debian: sudo apt install libspdlog-dev
 *   # vcpkg: vcpkg install spdlog
 *   # conan: spdlog/[>=1.14.0]
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

// =========================================================================
// Windows GDI (wingdi.h, pulled in by windows.h) defines ERROR and DEBUG as
// preprocessor macros (#define ERROR 0). When any translation unit includes
// windows.h before this header, those macros clobber our `Level` enum members
// (ERROR/DEBUG) and the NLog API, producing cascades of C2059/C2065 errors.
// Undefine them here so our identifiers are well-formed. The transport/webrtc
// TUs that include this header do not rely on the GDI ERROR/DEBUG macros.
// =========================================================================
#ifdef ERROR
#undef ERROR
#endif
#ifdef DEBUG
#undef DEBUG
#endif

// =========================================================================
// NSDK_USE_SPDLOG: production builds use spdlog.
// Without it, falls back to lightweight async ring buffer for dev/testing.
// =========================================================================

#ifdef NSDK_USE_SPDLOG

#ifndef SPDLOG_ACTIVE_LEVEL
    #define SPDLOG_ACTIVE_LEVEL SPDLOG_LEVEL_INFO
#endif

#include <spdlog/spdlog.h>
#include <spdlog/async.h>
#include <spdlog/sinks/stderr_color_sink.h>
#include <spdlog/sinks/rotating_file_sink.h>

#include <memory>
#include <string>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <atomic>

namespace NLog
{
    enum class Level : int {
        DEBUG = 0, INFO = 1, WARN = 2, ERROR = 3, CRITICAL = 4, OFF = 5
    };

    // -------------------------------------------------------------------------
    // Error sink hook — lets an observability backend (Sentry/Telemetry) receive
    // every error/critical log without coupling NLog to it. Telemetry::Init
    // registers a sink; level is the NLog::Level int (3=ERROR, 4=CRITICAL).
    // C++17 inline variable => one shared instance across all translation units.
    // -------------------------------------------------------------------------
    using ErrorSink = void (*)(int level, const char* tag, const char* message);
    inline std::atomic<ErrorSink> g_errorSink{nullptr};
    inline void SetErrorSink(ErrorSink sink) { g_errorSink.store(sink); }

    // =====================================================================
    // Logger singleton — wraps spdlog async logger
    //
    // From spdlog official docs:
    //   spdlog::init_thread_pool(8192, 1);
    //   auto logger = make_shared<spdlog::async_logger>(
    //       "name", sinks.begin(), sinks.end(),
    //       spdlog::thread_pool(),
    //       spdlog::async_overflow_policy::overrun_oldest);
    //   spdlog::flush_every(chrono::seconds(3));
    //   logger->enable_backtrace(32);
    //
    // Rotating file from spdlog docs:
    //   auto max_size = 1048576 * 5; // 5MB
    //   auto max_files = 3;
    //   auto logger = spdlog::rotating_logger_mt("name", "path", max_size, max_files);
    // =====================================================================

    class Logger
    {
    public:
        static Logger& Instance()
        {
            static Logger instance;
            return instance;
        }

        std::shared_ptr<spdlog::logger>& Get() { return m_logger; }

        void SetLevel(Level level)
        {
            m_logger->set_level(ToSpdlogLevel(level));
        }

    private:
        Logger()
        {
            // spdlog docs: "default thread pool settings can be modified
            // *before* creating the async logger"
            spdlog::init_thread_pool(8192, 1);

            // Stderr sink (colored)
            auto stderrSink = std::make_shared<spdlog::sinks::stderr_color_sink_mt>();
            stderrSink->set_level(spdlog::level::debug);

            // Rotating file sink: 50MB per file, 5 rotated files
            // spdlog docs: rotating_file_sink_mt(filename, max_size, max_files)
            std::string logPath;
#ifdef _WIN32
            const char* temp = std::getenv("TEMP");
            logPath = temp ? std::string(temp) + "\\nsdk\\nsdk.log" : "nsdk.log";
#else
            logPath = "/var/log/nsdk/nsdk.log";
#endif
            std::shared_ptr<spdlog::sinks::rotating_file_sink_mt> fileSink;
            try
            {
                fileSink = std::make_shared<spdlog::sinks::rotating_file_sink_mt>(
                    logPath, 1048576 * 50, 5);
                fileSink->set_level(spdlog::level::debug);
            }
            catch (const spdlog::spdlog_ex&)
            {
                fileSink = nullptr; // Continue with stderr only
            }

            // Multi-sink async logger
            // spdlog docs: "auto logger = make_shared<spdlog::async_logger>(
            //   "name", sinks.begin(), sinks.end(), spdlog::thread_pool(),
            //   spdlog::async_overflow_policy::overrun_oldest);"
            std::vector<spdlog::sink_ptr> sinks = { stderrSink };
            if (fileSink) sinks.push_back(fileSink);

            m_logger = std::make_shared<spdlog::async_logger>(
                "nsdk",
                sinks.begin(), sinks.end(),
                spdlog::thread_pool(),
                spdlog::async_overflow_policy::overrun_oldest);

            m_logger->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%n] [%^%l%$] %v");
            m_logger->set_level(spdlog::level::info);

            // spdlog docs: "periodically flush all *registered* loggers every 3 seconds"
            spdlog::flush_every(std::chrono::seconds(3));

            // spdlog docs: "store the latest 32 messages in a buffer.
            // e.g. if some error happened: dump_backtrace()"
            m_logger->enable_backtrace(32);

            spdlog::set_default_logger(m_logger);
        }

        ~Logger() { spdlog::shutdown(); }

        static spdlog::level::level_enum ToSpdlogLevel(Level level)
        {
            switch (level)
            {
            case Level::DEBUG:    return spdlog::level::debug;
            case Level::INFO:     return spdlog::level::info;
            case Level::WARN:     return spdlog::level::warn;
            case Level::ERROR:    return spdlog::level::err;
            case Level::CRITICAL: return spdlog::level::critical;
            case Level::OFF:      return spdlog::level::off;
            default:              return spdlog::level::info;
            }
        }

        std::shared_ptr<spdlog::logger> m_logger;
    };

    // =====================================================================
    // Public API — printf-style for backward compat with all call sites
    // =====================================================================

    namespace detail
    {
        inline void LogPrintf(spdlog::level::level_enum level,
                              const char* tag, const char* fmt, va_list args)
        {
            auto& logger = Logger::Instance().Get();
            if (!logger->should_log(level)) return;

            char buf[1024];
            vsnprintf(buf, sizeof(buf), fmt, args);
            logger->log(level, "[{}] {}", tag, buf);

            // Forward error/critical to the observability sink (Sentry) if set.
            if (level >= spdlog::level::err)
            {
                if (auto sink = g_errorSink.load())
                {
                    int nlevel = (level >= spdlog::level::critical) ? 4 : 3;
                    sink(nlevel, tag ? tag : "nsdk", buf);
                }
            }
        }
    }

    static inline void Info(const char* tag, const char* fmt, ...)
    {
        va_list args; va_start(args, fmt);
        detail::LogPrintf(spdlog::level::info, tag, fmt, args);
        va_end(args);
    }

    static inline void Error(const char* tag, const char* fmt, ...)
    {
        va_list args; va_start(args, fmt);
        detail::LogPrintf(spdlog::level::err, tag, fmt, args);
        va_end(args);
        // spdlog docs: "if some error happened: dump_backtrace()"
        Logger::Instance().Get()->dump_backtrace();
    }

    static inline void Warning(const char* tag, const char* fmt, ...)
    {
        va_list args; va_start(args, fmt);
        detail::LogPrintf(spdlog::level::warn, tag, fmt, args);
        va_end(args);
    }

    static inline void Debug(const char* tag, const char* fmt, ...)
    {
#if SPDLOG_ACTIVE_LEVEL <= SPDLOG_LEVEL_DEBUG
        va_list args; va_start(args, fmt);
        detail::LogPrintf(spdlog::level::debug, tag, fmt, args);
        va_end(args);
#else
        (void)tag; (void)fmt;
#endif
    }

    static inline void Critical(const char* tag, const char* fmt, ...)
    {
        va_list args; va_start(args, fmt);
        detail::LogPrintf(spdlog::level::critical, tag, fmt, args);
        va_end(args);
        Logger::Instance().Get()->dump_backtrace();
        Logger::Instance().Get()->flush();
    }

    static inline void SetLevel(Level level)
    {
        Logger::Instance().SetLevel(level);
    }

    // Direct spdlog access for fmt-style logging in new code:
    //   NLog::GetLogger()->info("Session {} connected from {}", sessionId, ip);
    static inline std::shared_ptr<spdlog::logger>& GetLogger()
    {
        return Logger::Instance().Get();
    }

} // namespace NLog

#else // !NSDK_USE_SPDLOG — lightweight fallback

#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <atomic>
#include <thread>
#include <chrono>

#ifndef NSDK_LOG_LEVEL
    #define NSDK_LOG_LEVEL 1
#endif

namespace NLog
{
    enum class Level : int { DEBUG = 0, INFO = 1, WARN = 2, ERROR = 3, OFF = 4 };

    struct LogEntry
    {
        static constexpr size_t MAX_MSG = 480;
        char message[MAX_MSG];
        char tag[24];
        Level level;
        std::atomic<uint32_t> state{FREE};

        // A writer owns the slot from FREE to READY, the flush thread from READY
        // to FREE. The release/acquire pair on `state` publishes the other fields.
        enum : uint32_t { FREE, WRITING, READY };
    };

    class AsyncLogger
    {
    public:
        static constexpr size_t RING_SIZE = 1024;

        static AsyncLogger& Instance()
        {
            static AsyncLogger instance;
            return instance;
        }

        void SetLevel(Level level) { m_minLevel.store(static_cast<int>(level)); }

        bool IsEnabled(Level level) const
        {
            return static_cast<int>(level) >= m_minLevel.load(std::memory_order_relaxed);
        }

        void Write(Level level, const char* tag, const char* fmt, va_list args)
        {
            if (!IsEnabled(level)) return;

            size_t idx = m_writeIdx.fetch_add(1, std::memory_order_relaxed) % RING_SIZE;
            LogEntry& entry = m_ring[idx];

            uint32_t expected = LogEntry::FREE;
            if (!entry.state.compare_exchange_strong(expected, LogEntry::WRITING,
                                                     std::memory_order_acquire,
                                                     std::memory_order_relaxed))
            {
                m_droppedCount.fetch_add(1, std::memory_order_relaxed);
                return;
            }

            entry.level = level;
            size_t tagLen = tag ? strlen(tag) : 0;
            if (tagLen >= sizeof(entry.tag)) tagLen = sizeof(entry.tag) - 1;
            if (tag) memcpy(entry.tag, tag, tagLen);
            entry.tag[tagLen] = '\0';

            vsnprintf(entry.message, LogEntry::MAX_MSG, fmt, args);

            entry.state.store(LogEntry::READY, std::memory_order_release);
        }

        void Start()
        {
            if (m_running.exchange(true)) return;
            m_flushThread = std::thread([this]() { FlushLoop(); });
        }

        void Stop()
        {
            if (!m_running.exchange(false)) return;
            if (m_flushThread.joinable()) m_flushThread.join();
            FlushAll();
        }

    private:
        AsyncLogger()
        {
            Start();
        }

        ~AsyncLogger() { Stop(); }

        void FlushLoop()
        {
            while (m_running.load(std::memory_order_relaxed))
            {
                FlushAll();
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }

        void FlushAll()
        {
            size_t writeIdx = m_writeIdx.load(std::memory_order_acquire);
            bool flushed = false;

            while (m_readIdx < writeIdx)
            {
                size_t idx = m_readIdx % RING_SIZE;
                LogEntry& entry = m_ring[idx];

                const uint32_t state = entry.state.load(std::memory_order_acquire);
                if (state == LogEntry::WRITING) break; // finished by the next flush
                if (state == LogEntry::READY)
                {
                    const char* levelStr = "";
                    switch (entry.level)
                    {
                    case Level::DEBUG: levelStr = "DEBUG"; break;
                    case Level::INFO:  levelStr = "INFO";  break;
                    case Level::WARN:  levelStr = "WARN";  break;
                    case Level::ERROR: levelStr = "ERROR"; break;
                    default: break;
                    }

                    fprintf(stderr, "[%s][%s] %s\n", levelStr, entry.tag, entry.message);
                    entry.state.store(LogEntry::FREE, std::memory_order_release);
                    flushed = true;
                }

                m_readIdx++;
            }

            size_t dropped = m_droppedCount.exchange(0, std::memory_order_relaxed);
            if (dropped > 0)
            {
                fprintf(stderr, "[WARN][NLog] %zu messages dropped (ring buffer full)\n", dropped);
                flushed = true;
            }

            if (flushed) fflush(stderr);
        }

        LogEntry m_ring[RING_SIZE];
        std::atomic<size_t> m_writeIdx{0};
        size_t m_readIdx = 0;
        std::atomic<int> m_minLevel{NSDK_LOG_LEVEL};
        std::atomic<bool> m_running{false};
        std::atomic<size_t> m_droppedCount{0};
        std::thread m_flushThread;
    };

    static inline void Info(const char* tag, const char* fmt, ...)
    {
        va_list args; va_start(args, fmt);
        AsyncLogger::Instance().Write(Level::INFO, tag, fmt, args);
        va_end(args);
    }

    static inline void Error(const char* tag, const char* fmt, ...)
    {
        va_list args; va_start(args, fmt);
        AsyncLogger::Instance().Write(Level::ERROR, tag, fmt, args);
        va_end(args);
        fflush(stderr);
    }

    static inline void Warning(const char* tag, const char* fmt, ...)
    {
        va_list args; va_start(args, fmt);
        AsyncLogger::Instance().Write(Level::WARN, tag, fmt, args);
        va_end(args);
    }

    static inline void Debug(const char* tag, const char* fmt, ...)
    {
#if NSDK_LOG_LEVEL <= 0
        va_list args; va_start(args, fmt);
        AsyncLogger::Instance().Write(Level::DEBUG, tag, fmt, args);
        va_end(args);
#else
        (void)tag; (void)fmt;
#endif
    }

    static inline void SetLevel(Level level)
    {
        AsyncLogger::Instance().SetLevel(level);
    }

} // namespace NLog

#endif // NSDK_USE_SPDLOG

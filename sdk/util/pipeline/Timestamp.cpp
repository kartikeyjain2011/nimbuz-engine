/*
 * NimbusStream SDK — High-Resolution Timestamp Utilities (Implementation)
 * Namespace: nsdk::util
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "Timestamp.h"

#include <cstdio>

namespace nsdk::util
{
    int64_t Timestamp::s_NTPOffsetUs = 0;
    bool    Timestamp::s_NTPSynced   = false;

    int64_t Timestamp::NowUs()
    {
        auto now = std::chrono::steady_clock::now();
        return std::chrono::duration_cast<std::chrono::microseconds>(
            now.time_since_epoch()).count();
    }

    int64_t Timestamp::NowMs()
    {
        auto now = std::chrono::steady_clock::now();
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            now.time_since_epoch()).count();
    }

    double Timestamp::NowSec()
    {
        auto now = std::chrono::steady_clock::now();
        return std::chrono::duration<double>(now.time_since_epoch()).count();
    }

    int64_t Timestamp::WallClockUs()
    {
        auto now = std::chrono::system_clock::now();
        return std::chrono::duration_cast<std::chrono::microseconds>(
            now.time_since_epoch()).count();
    }

    std::string Timestamp::FormatTime(int64_t us)
    {
        int64_t totalMs = us / 1000;
        int ms  = static_cast<int>(totalMs % 1000);
        int sec = static_cast<int>((totalMs / 1000) % 60);
        int min = static_cast<int>((totalMs / 60000) % 60);
        int hr  = static_cast<int>(totalMs / 3600000);

        char buf[32];
        std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d.%03d", hr, min, sec, ms);
        return buf;
    }

    std::string Timestamp::FormatDuration(int64_t us)
    {
        if (us < 1000)
        {
            return std::to_string(us) + "us";
        }
        if (us < 1'000'000)
        {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.1fms", static_cast<double>(us) / 1000.0);
            return buf;
        }

        double sec = static_cast<double>(us) / 1'000'000.0;
        if (sec < 60.0)
        {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.1fs", sec);
            return buf;
        }

        int totalSec = static_cast<int>(sec);
        int m = totalSec / 60;
        int s = totalSec % 60;
        if (m < 60)
        {
            return std::to_string(m) + "m " + std::to_string(s) + "s";
        }

        int h = m / 60;
        m = m % 60;
        return std::to_string(h) + "h " + std::to_string(m) + "m " + std::to_string(s) + "s";
    }

    void Timestamp::SetNTPOffset(int64_t offsetUs)
    {
        s_NTPOffsetUs = offsetUs;
        s_NTPSynced = true;
    }

    int64_t Timestamp::NTPTimeUs()
    {
        return NowUs() + s_NTPOffsetUs;
    }

    bool Timestamp::HasNTPSync()
    {
        return s_NTPSynced;
    }

} // namespace nsdk::util

/*
 * NimbusStream SDK — High-Resolution Timestamp Utilities
 * AMD ref: sdk/util/pipeline/ (AMF timestamp helpers)
 * Namespace: nsdk::util
 *
 * Monotonic clock, NTP sync, and timestamp conversion utilities
 * for the media pipeline. All timestamps are in microseconds.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>
#include <chrono>
#include <string>

namespace nsdk::util
{
    class Timestamp
    {
    public:
        /// Get current monotonic time in microseconds.
        static int64_t NowUs();

        /// Get current monotonic time in milliseconds.
        static int64_t NowMs();

        /// Get current monotonic time in seconds (double precision).
        static double NowSec();

        /// Get current wall-clock time in microseconds since epoch.
        static int64_t WallClockUs();

        /// Convert microseconds to milliseconds.
        static constexpr double UsToMs(int64_t us) { return static_cast<double>(us) / 1000.0; }

        /// Convert milliseconds to microseconds.
        static constexpr int64_t MsToUs(double ms) { return static_cast<int64_t>(ms * 1000.0); }

        /// Convert microseconds to seconds.
        static constexpr double UsToSec(int64_t us) { return static_cast<double>(us) / 1'000'000.0; }

        /// Convert seconds to microseconds.
        static constexpr int64_t SecToUs(double sec) { return static_cast<int64_t>(sec * 1'000'000.0); }

        /// Convert a frame rate to frame duration in microseconds.
        static constexpr int64_t FpsToDurationUs(double fps)
        {
            return (fps > 0.0) ? static_cast<int64_t>(1'000'000.0 / fps) : 0;
        }

        /// Format a timestamp as "HH:MM:SS.mmm".
        static std::string FormatTime(int64_t us);

        /// Format a duration as "Xh Ym Zs" or "Xms".
        static std::string FormatDuration(int64_t us);

        // ── NTP sync ─────────────────────────────────────────────────────

        /// Set the NTP offset (difference between NTP time and local monotonic).
        static void SetNTPOffset(int64_t offsetUs);

        /// Get the NTP-corrected time in microseconds.
        static int64_t NTPTimeUs();

        /// Check if NTP offset has been set.
        static bool HasNTPSync();

    private:
        static int64_t s_NTPOffsetUs;
        static bool    s_NTPSynced;
    };

} // namespace nsdk::util

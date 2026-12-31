/*
 * NimbusStream SDK — Telemetry (Sentry) integration
 *
 * Enterprise crash + error observability for the native streaming server.
 * Wraps the official Sentry Native SDK (sentry-native, MIT). Build-safe:
 * when NSDK_HAS_SENTRY is not defined, every call is a no-op so the rest of
 * the codebase compiles and links unchanged.
 *
 * What it gives us:
 *   - Automatic crash capture (minidump + stack) for native faults such as
 *     the nvcuda64.dll 0xC0000005 access-violation seen on client reconnect,
 *     uploaded to Sentry with the full call stack.
 *   - Manual error/warning events (CaptureError) for logical failures
 *     (e.g. "session refused", "capture stalled", "appsrc push failed").
 *   - Breadcrumbs for the signaling/capture lifecycle so a crash report
 *     carries the events that led up to it.
 *
 * Sources verified 1:1:
 *   - Sentry Native usage: docs.sentry.io/platforms/native/  (sentry_init,
 *     sentry_options_*, sentry_capture_event, sentry_value_*, sentry_close,
 *     sentry_add_breadcrumb). API matches sentry.h in the sentry-native repo.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */
#pragma once

#include <string>

namespace nsdk::util
{
    class Telemetry
    {
    public:
        enum class Level { Debug, Info, Warning, Error, Fatal };

        // Initialize Sentry. dsn empty => read SENTRY_DSN env. Returns true if
        // telemetry is active (DSN present and SDK compiled in). Safe to call once.
        static bool Init(const std::string& dsn,
                         const std::string& environment,
                         const std::string& release);

        // Flush + shut down the SDK. Call once at process exit.
        static void Shutdown();

        static bool IsEnabled();

        // Capture a discrete event (logical error). category is used as a tag.
        static void CaptureMessage(Level level, const char* category, const char* message);

        // Convenience: error-level event.
        static void CaptureError(const char* category, const char* message);

        // Add a breadcrumb (trail of events that precede a crash/error).
        static void AddBreadcrumb(Level level, const char* category, const char* message);

        // Set a tag on the global scope (e.g. session id, codec).
        static void SetTag(const char* key, const char* value);
    };

} // namespace nsdk::util

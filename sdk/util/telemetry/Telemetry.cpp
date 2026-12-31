/*
 * NimbusStream SDK — Telemetry (Sentry) implementation
 *
 * Backed by the official Sentry Native SDK. When NSDK_HAS_SENTRY is not
 * defined (SDK not available at configure time), every method is a no-op so
 * the build and runtime are unaffected.
 *
 * API used (verified against sentry-native sentry.h / docs.sentry.io/platforms/native):
 *   sentry_options_new / set_dsn / set_release / set_environment /
 *   set_database_path / set_handler_path (crashpad) / set_debug
 *   sentry_init / sentry_close
 *   sentry_value_new_event / new_message_event / new_breadcrumb
 *   sentry_capture_event / sentry_add_breadcrumb / sentry_set_tag
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "Telemetry.h"

#include <atomic>
#include <cstdlib>
#include <string>

#ifdef _WIN32
#include <cwchar>    // _wgetenv
#endif

#ifdef NSDK_HAS_SENTRY
#include <sentry.h>
#endif

namespace nsdk::util
{
    namespace
    {
        std::atomic<bool> g_enabled{false};

#ifdef NSDK_HAS_SENTRY
        sentry_level_e ToSentryLevel(Telemetry::Level level)
        {
            switch (level)
            {
            case Telemetry::Level::Debug:   return SENTRY_LEVEL_DEBUG;
            case Telemetry::Level::Info:    return SENTRY_LEVEL_INFO;
            case Telemetry::Level::Warning: return SENTRY_LEVEL_WARNING;
            case Telemetry::Level::Error:   return SENTRY_LEVEL_ERROR;
            case Telemetry::Level::Fatal:   return SENTRY_LEVEL_FATAL;
            default:                        return SENTRY_LEVEL_INFO;
            }
        }
#endif
    } // namespace

    bool Telemetry::Init(const std::string& dsn,
                         const std::string& environment,
                         const std::string& release)
    {
#ifdef NSDK_HAS_SENTRY
        // Resolve DSN: explicit arg > SENTRY_DSN env. Empty => disabled.
        std::string effectiveDsn = dsn;
        if (effectiveDsn.empty())
        {
            const char* env = std::getenv("SENTRY_DSN");
            if (env) effectiveDsn = env;
        }
        if (effectiveDsn.empty())
            return false;

        sentry_options_t* options = sentry_options_new();
        sentry_options_set_dsn(options, effectiveDsn.c_str());
        if (!environment.empty())
            sentry_options_set_environment(options, environment.c_str());
        if (!release.empty())
            sentry_options_set_release(options, release.c_str());

        // Quickstart 1:1: enable SDK debug logging when SENTRY_DEBUG is set.
        {
            const char* dbg = std::getenv("SENTRY_DEBUG");
            if (dbg && (*dbg == '1' || *dbg == 't' || *dbg == 'T'))
                sentry_options_set_debug(options, 1);
        }

        // Crash database + (Windows) crashpad handler location. The handler exe
        // is shipped next to the server binary by the build (crashpad_handler.exe).
        //
        // Per docs.sentry.io/platforms/native/configuration/options/#database-path:
        // "we strongly urge you to provide an explicit database path for
        // production deployments... the path relative to the CWD will not be
        // writable. Store the database in your application's user-specific
        // data/cache directory (e.g., under %AppData%\Local on Windows)."
#ifdef _WIN32
        {
            // Use %LOCALAPPDATA%\nimbus-sdk\.sentry-native for production.
            std::wstring dbPath = L".sentry-native";
            const wchar_t* appdata = _wgetenv(L"LOCALAPPDATA");
            if (appdata && *appdata)
            {
                dbPath = std::wstring(appdata) + L"\\nimbus-sdk\\.sentry-native";
            }
            sentry_options_set_database_pathw(options, dbPath.c_str());
        }
        // If a crashpad handler is bundled, point at it; otherwise inproc backend.
        const char* handler = std::getenv("SENTRY_HANDLER_PATH");
        if (handler && *handler)
            sentry_options_set_handler_path(options, handler);
#else
        {
            // Use $XDG_CACHE_HOME/nimbus-sdk/.sentry-native or fallback to
            // $HOME/.cache/nimbus-sdk/.sentry-native for production.
            std::string dbPath = ".sentry-native";
            const char* xdgCache = std::getenv("XDG_CACHE_HOME");
            const char* home = std::getenv("HOME");
            if (xdgCache && *xdgCache)
                dbPath = std::string(xdgCache) + "/nimbus-sdk/.sentry-native";
            else if (home && *home)
                dbPath = std::string(home) + "/.cache/nimbus-sdk/.sentry-native";
            sentry_options_set_database_path(options, dbPath.c_str());
        }
#endif

        // Per docs.sentry.io/platforms/native/configuration/options/#enable_logs:
        // enable_logs: enables sentry_log_X() structured log API.
        // Added in sentry-native 0.13.9, default ON in 0.14.0+.
        // We use 0.14.2 so this is available.
        sentry_options_set_enable_logs(options, 1);

        // Upload crashed-process memory pages relevant to the crash.
        sentry_options_set_max_breadcrumbs(options, 100);

        const int rv = sentry_init(options);
        g_enabled.store(rv == 0);
        return rv == 0;
#else
        (void)dsn; (void)environment; (void)release;
        return false;
#endif
    }

    void Telemetry::Shutdown()
    {
#ifdef NSDK_HAS_SENTRY
        if (g_enabled.exchange(false))
            sentry_close();
#endif
    }

    bool Telemetry::IsEnabled()
    {
        return g_enabled.load();
    }

    void Telemetry::CaptureMessage(Level level, const char* category, const char* message)
    {
#ifdef NSDK_HAS_SENTRY
        if (!g_enabled.load()) return;
        sentry_value_t event = sentry_value_new_message_event(
            ToSentryLevel(level),
            category ? category : "nsdk",
            message ? message : "");
        sentry_capture_event(event);
#else
        (void)level; (void)category; (void)message;
#endif
    }

    void Telemetry::CaptureError(const char* category, const char* message)
    {
        CaptureMessage(Level::Error, category, message);
    }

    void Telemetry::AddBreadcrumb(Level level, const char* category, const char* message)
    {
#ifdef NSDK_HAS_SENTRY
        if (!g_enabled.load()) return;
        sentry_value_t crumb = sentry_value_new_breadcrumb("default", message ? message : "");
        sentry_value_set_by_key(crumb, "category",
                                sentry_value_new_string(category ? category : "nsdk"));
        sentry_value_set_by_key(crumb, "level",
                                sentry_value_new_string(
                                    level == Level::Error   ? "error"   :
                                    level == Level::Warning ? "warning" :
                                    level == Level::Fatal   ? "fatal"   :
                                    level == Level::Debug   ? "debug"   : "info"));
        sentry_add_breadcrumb(crumb);
#else
        (void)level; (void)category; (void)message;
#endif
    }

    void Telemetry::SetTag(const char* key, const char* value)
    {
#ifdef NSDK_HAS_SENTRY
        if (!g_enabled.load() || !key || !value) return;
        sentry_set_tag(key, value);
#else
        (void)key; (void)value;
#endif
    }

} // namespace nsdk::util

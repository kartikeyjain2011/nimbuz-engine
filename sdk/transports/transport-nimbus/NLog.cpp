/*
 * NimbusStream SDK — Logging Implementation (Linker Stub)
 *
 * NLog.h defines all logging functions as static inline in the header,
 * so no symbols are emitted unless this TU is compiled. This file
 * exists solely to ensure the NLog::AsyncLogger singleton (non-spdlog
 * fallback path) and NLog::Logger singleton (spdlog path) are
 * instantiated in exactly one translation unit, satisfying the linker.
 *
 * When NSDK_USE_SPDLOG is defined:
 *   - Forces instantiation of NLog::Logger (spdlog async logger)
 *   - The singleton owns the spdlog thread pool and sinks
 *
 * When NSDK_USE_SPDLOG is NOT defined:
 *   - Forces instantiation of NLog::AsyncLogger (ring buffer logger)
 *   - The singleton owns the flush thread
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "NLog.h"

// Force singleton instantiation in this translation unit.
// The header uses static inline functions that reference the singleton,
// but without an explicit reference here the compiler may not emit
// the singleton's constructor/destructor in any TU, causing linker
// errors for the static local variable.

namespace
{
#ifdef NSDK_USE_SPDLOG
    // Touch the spdlog Logger singleton so it gets instantiated here
    [[maybe_unused]] static auto& g_loggerInstance = NLog::Logger::Instance();
#else
    // Touch the AsyncLogger singleton so it gets instantiated here
    [[maybe_unused]] static auto& g_loggerInstance = NLog::AsyncLogger::Instance();
#endif
}

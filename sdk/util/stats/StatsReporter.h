/*
 * NimbusStream SDK — Stats Reporter
 * AMD ref: sdk/util/stats/ (stats export)
 * Namespace: nsdk::util
 *
 * Aggregates stats from all components and clients, exports as
 * JSON for the HTTP stats endpoint and Prometheus-compatible metrics.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "ComponentStats.h"
#include "ClientStats.h"

#include <string>
#include <vector>
#include <mutex>
#include <memory>
#include <functional>
#include <atomic>
#include <thread>
#include <chrono>

namespace nsdk::util
{
    class StatsReporter
    {
    public:
        typedef std::shared_ptr<StatsReporter> Ptr;

        struct Config
        {
            int64_t     reportIntervalMs    = 5000;     // 5s between reports
            bool        enablePrometheus    = true;
            bool        enableJSON          = true;
            std::string prometheusPrefix    = "nsdk_";
        };

        using ReportCallback = std::function<void(const std::string& json)>;

        StatsReporter();
        ~StatsReporter();

        void Init(const Config& config);
        void Shutdown();

        // ── Registration ─────────────────────────────────────────────────

        void RegisterComponent(ComponentStats::Ptr stats);
        void UnregisterComponent(const std::string& name);

        void RegisterClient(ClientStats::Ptr stats);
        void UnregisterClient(const std::string& clientId);

        // ── Callbacks ────────────────────────────────────────────────────

        void SetReportCallback(ReportCallback callback);

        // ── Export ───────────────────────────────────────────────────────

        /// Generate a JSON report of all stats.
        std::string GenerateJSON() const;

        /// Generate Prometheus-compatible metrics text.
        std::string GeneratePrometheus() const;

        /// Get a summary string for logging.
        std::string GenerateSummary() const;

    private:
        void ReportLoop();

        Config                              m_Config;
        std::vector<ComponentStats::Ptr>    m_Components;
        std::vector<ClientStats::Ptr>       m_Clients;
        ReportCallback                      m_Callback;
        std::atomic<bool>                   m_Running{false};
        std::thread                         m_ReportThread;
        mutable std::recursive_mutex                  m_Guard;
    };

} // namespace nsdk::util

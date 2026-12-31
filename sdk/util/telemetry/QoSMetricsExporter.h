/*
 * NimbusStream SDK — QoS Metrics Exporter (Prometheus text format)
 *
 * Consumes QoSObservabilityConfig (NVIDIA VIOS debug-section derived) and the
 * live ABREngine::TelemetrySnapshot to produce Prometheus text-format metrics.
 *
 * Design:
 *   - No new HTTP server and no heavy prometheus-cpp dependency: the exporter
 *     produces a metrics string that any existing HTTP surface (e.g. the
 *     SignalingHandler NVCF endpoints) can serve at /metrics.
 *   - A sampler thread pulls a caller-supplied snapshot provider every
 *     qosCaptureIntervalSec and re-renders the cached metrics text every
 *     qosPublishIntervalSec — mirroring VIOS qos_data_capture_interval_sec /
 *     qos_data_publish_interval_sec semantics.
 *
 * This is the runtime consumer that makes QoSObservabilityConfig live (VIOS
 * enable_qos_monitoring / enable_prometheus / prometheus_port).
 *
 * Namespace: nsdk::util
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "QoSObservabilityConfig.h"
#include "video/ABREngine.h"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace nsdk::util
{
    // ─────────────────────────────────────────────────────────────────────────
    // QoSMetricsExporter — renders ABR telemetry as Prometheus text metrics.
    // ─────────────────────────────────────────────────────────────────────────
    class QoSMetricsExporter
    {
    public:
        // Provider returns the latest telemetry snapshot for a session. The
        // exporter calls it on the sampler thread; it must be thread-safe
        // (ABREngine::GetTelemetrySnapshot already locks internally).
        using SnapshotProvider = std::function<nsdk::video::ABREngine::TelemetrySnapshot()>;

        explicit QoSMetricsExporter(QoSObservabilityConfig config);
        ~QoSMetricsExporter();

        // Start/stop the background sampler. sessionId/vmId are attached as
        // Prometheus labels on every metric. Start() is a no-op when
        // enableQoSMonitoring is false.
        void Start(SnapshotProvider provider,
                   const std::string& sessionId,
                   const std::string& vmId);
        void Stop();

        // Latest rendered Prometheus text (thread-safe). Serve this from /metrics.
        std::string GetMetricsText() const;

        // Stateless one-shot renderer — exposed for tests and for callers that
        // want to render without running the sampler thread.
        static std::string RenderPrometheus(const nsdk::video::ABREngine::TelemetrySnapshot& s,
                                            const std::string& sessionId,
                                            const std::string& vmId);

        const QoSObservabilityConfig& Config() const noexcept { return m_config; }

    private:
        void SamplerLoop();

        QoSObservabilityConfig  m_config;
        SnapshotProvider        m_provider;
        std::string             m_sessionId;
        std::string             m_vmId;

        std::atomic<bool>       m_running{false};
        std::thread             m_samplerThread;

        mutable std::mutex      m_textMutex;
        std::string             m_metricsText;
    };

} // namespace nsdk::util

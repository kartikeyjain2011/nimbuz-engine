/*
 * NimbusStream SDK — QoS Observability Configuration
 *
 * Extracts NVIDIA VIOS's QoS/metrics observability knobs (VIOS Config `debug`
 * section) into a single typed config the streaming server can consume to
 * drive its Prometheus exporter and QoS logging cadence.
 *
 * NVIDIA VIOS `debug` section (paraphrased for compliance):
 *   enable_qos_monitoring          → periodic QoS metric capture
 *   qos_data_capture_interval_sec  → how often QoS samples are captured (1s)
 *   qos_data_publish_interval_sec  → how often captured QoS is published (5s)
 *   enable_prometheus              → expose metrics on a Prometheus endpoint
 *   prometheus_port                → Prometheus scrape port (8080)
 *   enable_perf_logging            → per-component performance logging
 *   enable_latency_logging         → end-to-end latency logging
 *
 * This pairs with:
 *   - ABREngine::GetTelemetrySnapshot() (bitrate/rtt/jitter/loss/qp/fps)
 *   - util::Telemetry (Sentry crash/error events)
 * to give a complete metrics + tracing + crash picture.
 *
 * Header-only + env override so it can be used from the server main() without
 * a build-system change.
 *
 * Namespace: nsdk::util
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>
#include <cstdlib>
#include <string>

namespace nsdk::util
{
    // ─────────────────────────────────────────────────────────────────────────
    // QoSObservabilityConfig — VIOS debug-section derived observability knobs.
    // All intervals are in seconds (VIOS convention).
    // ─────────────────────────────────────────────────────────────────────────
    struct QoSObservabilityConfig
    {
        // Master switch for periodic QoS metric capture (VIOS enable_qos_monitoring).
        bool     enableQoSMonitoring        = true;

        // Sampling cadence: how often QoS metrics are captured from the pipeline
        // (VIOS qos_data_capture_interval_sec = 1).
        uint32_t qosCaptureIntervalSec      = 1;

        // Publish cadence: how often captured QoS is flushed to the exporter /
        // logs (VIOS qos_data_publish_interval_sec = 5). Must be >= capture.
        uint32_t qosPublishIntervalSec      = 5;

        // Prometheus exporter (VIOS enable_prometheus / prometheus_port = 8080).
        bool     enablePrometheus           = false;
        uint16_t prometheusPort             = 8080;

        // Per-component performance logging (VIOS enable_perf_logging).
        bool     enablePerfLogging          = true;

        // End-to-end latency logging (VIOS enable_latency_logging).
        bool     enableLatencyLogging       = false;

        // ─────────────────────────────────────────────────────────────────────
        // FromEnv — overlay environment variables onto the VIOS-derived defaults.
        // Recognized (all optional):
        //   NIMBUS_QOS_MONITORING          0|1
        //   NIMBUS_QOS_CAPTURE_INTERVAL_SEC <uint>
        //   NIMBUS_QOS_PUBLISH_INTERVAL_SEC <uint>
        //   NIMBUS_PROMETHEUS              0|1
        //   NIMBUS_PROMETHEUS_PORT         <uint16>
        //   NIMBUS_PERF_LOGGING            0|1
        //   NIMBUS_LATENCY_LOGGING         0|1
        // ─────────────────────────────────────────────────────────────────────
        static QoSObservabilityConfig FromEnv()
        {
            QoSObservabilityConfig cfg;

            if (const char* v = std::getenv("NIMBUS_QOS_MONITORING"))
                cfg.enableQoSMonitoring = ParseBool(v, cfg.enableQoSMonitoring);
            if (const char* v = std::getenv("NIMBUS_QOS_CAPTURE_INTERVAL_SEC"))
                cfg.qosCaptureIntervalSec = ParseUInt(v, cfg.qosCaptureIntervalSec);
            if (const char* v = std::getenv("NIMBUS_QOS_PUBLISH_INTERVAL_SEC"))
                cfg.qosPublishIntervalSec = ParseUInt(v, cfg.qosPublishIntervalSec);
            if (const char* v = std::getenv("NIMBUS_PROMETHEUS"))
                cfg.enablePrometheus = ParseBool(v, cfg.enablePrometheus);
            if (const char* v = std::getenv("NIMBUS_PROMETHEUS_PORT"))
                cfg.prometheusPort = static_cast<uint16_t>(ParseUInt(v, cfg.prometheusPort));
            if (const char* v = std::getenv("NIMBUS_PERF_LOGGING"))
                cfg.enablePerfLogging = ParseBool(v, cfg.enablePerfLogging);
            if (const char* v = std::getenv("NIMBUS_LATENCY_LOGGING"))
                cfg.enableLatencyLogging = ParseBool(v, cfg.enableLatencyLogging);

            cfg.Normalize();
            return cfg;
        }

        // Enforce invariants: publish interval must not be shorter than capture,
        // and capture must be at least 1 second (0 would busy-loop the sampler).
        void Normalize() noexcept
        {
            if (qosCaptureIntervalSec == 0) qosCaptureIntervalSec = 1;
            if (qosPublishIntervalSec < qosCaptureIntervalSec)
                qosPublishIntervalSec = qosCaptureIntervalSec;
        }

    private:
        static bool ParseBool(const char* v, bool dflt) noexcept
        {
            if (!v || !*v) return dflt;
            if (v[0] == '1' || v[0] == 't' || v[0] == 'T' || v[0] == 'y' || v[0] == 'Y')
                return true;
            if (v[0] == '0' || v[0] == 'f' || v[0] == 'F' || v[0] == 'n' || v[0] == 'N')
                return false;
            return dflt;
        }

        static uint32_t ParseUInt(const char* v, uint32_t dflt) noexcept
        {
            if (!v || !*v) return dflt;
            char* end = nullptr;
            const unsigned long parsed = std::strtoul(v, &end, 10);
            if (end == v) return dflt; // no digits consumed
            return static_cast<uint32_t>(parsed);
        }
    };

} // namespace nsdk::util

/*
 * NimbusStream SDK — QoS Metrics Exporter (Implementation)
 *
 * See QoSMetricsExporter.h. Renders ABREngine telemetry to Prometheus text
 * format on the VIOS-derived capture/publish cadence.
 *
 * Namespace: nsdk::util
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "QoSMetricsExporter.h"

#include <chrono>
#include <sstream>

namespace nsdk::util
{
    namespace
    {
        // Escape a Prometheus label value (backslash, double-quote, newline).
        std::string EscapeLabel(const std::string& in)
        {
            std::string out;
            out.reserve(in.size() + 8);
            for (char c : in)
            {
                switch (c)
                {
                    case '\\': out += "\\\\"; break;
                    case '"':  out += "\\\""; break;
                    case '\n': out += "\\n";  break;
                    default:   out += c;      break;
                }
            }
            return out;
        }
    } // namespace

    QoSMetricsExporter::QoSMetricsExporter(QoSObservabilityConfig config)
        : m_config(config)
    {
        m_config.Normalize();
    }

    QoSMetricsExporter::~QoSMetricsExporter()
    {
        Stop();
    }

    void QoSMetricsExporter::Start(SnapshotProvider provider,
                                   const std::string& sessionId,
                                   const std::string& vmId)
    {
        if (!m_config.enableQoSMonitoring || !provider)
            return; // monitoring disabled or no data source
        if (m_running.load())
            return; // already running

        m_provider  = std::move(provider);
        m_sessionId = sessionId;
        m_vmId      = vmId;
        m_running   = true;
        m_samplerThread = std::thread(&QoSMetricsExporter::SamplerLoop, this);
    }

    void QoSMetricsExporter::Stop()
    {
        if (!m_running.exchange(false))
            return;
        if (m_samplerThread.joinable())
            m_samplerThread.join();
    }

    std::string QoSMetricsExporter::GetMetricsText() const
    {
        std::lock_guard<std::mutex> lock(m_textMutex);
        return m_metricsText;
    }

    void QoSMetricsExporter::SamplerLoop()
    {
        using clock = std::chrono::steady_clock;

        const auto captureInterval = std::chrono::seconds(m_config.qosCaptureIntervalSec);
        const auto publishInterval = std::chrono::seconds(m_config.qosPublishIntervalSec);

        auto lastPublish = clock::now();
        nsdk::video::ABREngine::TelemetrySnapshot latest{};

        while (m_running.load())
        {
            // Capture cadence (VIOS qos_data_capture_interval_sec).
            latest = m_provider();

            // Publish cadence (VIOS qos_data_publish_interval_sec): re-render the
            // cached metrics text no more often than the publish interval.
            const auto now = clock::now();
            if (now - lastPublish >= publishInterval)
            {
                std::string rendered = RenderPrometheus(latest, m_sessionId, m_vmId);
                {
                    std::lock_guard<std::mutex> lock(m_textMutex);
                    m_metricsText = std::move(rendered);
                }
                lastPublish = now;
            }

            std::this_thread::sleep_for(captureInterval);
        }

        // Final render on shutdown so /metrics reflects the last known state.
        std::string rendered = RenderPrometheus(latest, m_sessionId, m_vmId);
        std::lock_guard<std::mutex> lock(m_textMutex);
        m_metricsText = std::move(rendered);
    }

    std::string QoSMetricsExporter::RenderPrometheus(
        const nsdk::video::ABREngine::TelemetrySnapshot& s,
        const std::string& sessionId,
        const std::string& vmId)
    {
        const std::string labels =
            "{session=\"" + EscapeLabel(sessionId) +
            "\",vm=\"" + EscapeLabel(vmId) + "\"}";

        std::ostringstream os;
        os.setf(std::ios::fixed);
        os.precision(3);

        auto emit = [&](const char* name, const char* help, const char* type, double value)
        {
            os << "# HELP " << name << ' ' << help << '\n';
            os << "# TYPE " << name << ' ' << type << '\n';
            os << name << labels << ' ' << value << '\n';
        };

        // Process-level heartbeat. Prometheus marks the target missing when the
        // process is down, while this gauge gives alert rules a stable metric
        // when it is up even before a browser has connected.
        emit("nimbus_stream_server_up",
             "Whether the NimbusStreamServer process is alive and exporting metrics.",
             "gauge", 1.0);

        emit("nimbus_video_framerate_fps",
             "Current encoder output frame rate.", "gauge", s.framerate);
        emit("nimbus_video_bitrate_bps",
             "Current target video bitrate in bits per second.", "gauge",
             static_cast<double>(s.bitrateBps));
        emit("nimbus_video_width_pixels",
             "Current encoded frame width.", "gauge", static_cast<double>(s.width));
        emit("nimbus_video_height_pixels",
             "Current encoded frame height.", "gauge", static_cast<double>(s.height));
        emit("nimbus_video_qp_avg",
             "Average quantization parameter.", "gauge", s.avgQP);
        emit("nimbus_video_encode_time_ms",
             "Average per-frame encode time in milliseconds.", "gauge", s.avgEncodeTimeMs);

        emit("nimbus_abr_panic",
             "ABR panic state (1 = panic).", "gauge", s.panic ? 1.0 : 0.0);
        emit("nimbus_abr_profile_index",
             "Currently selected ABR profile index.", "gauge",
             static_cast<double>(s.profileIdx));
        emit("nimbus_abr_resolution_step_index",
             "Current resolution scaling step index.", "gauge",
             static_cast<double>(s.resolutionStepIdx));
        emit("nimbus_abr_stats_enabled",
             "Whether stats-based ABR is enabled (1 = enabled).", "gauge",
             s.statsEnabled ? 1.0 : 0.0);

        emit("nimbus_net_gcc_bandwidth_bps",
             "GCC-estimated available bandwidth in bits per second.", "gauge",
             static_cast<double>(s.gccBandwidthBps));
        emit("nimbus_net_rtt_ms",
             "Average round-trip time in milliseconds.", "gauge", s.avgRtt);
        emit("nimbus_net_jitter_ms",
             "Average jitter in milliseconds.", "gauge", s.avgJitter);
        emit("nimbus_net_packet_loss_ratio",
             "Average fractional packet loss (0..1).", "gauge", s.avgPacketLoss);
        emit("nimbus_net_nack_rate",
             "Average NACK rate.", "gauge", s.nackRate);

        emit("nimbus_sessions_active",
             "Number of active streaming sessions.", "gauge",
             static_cast<double>(s.sessionCount));

        return os.str();
    }

} // namespace nsdk::util

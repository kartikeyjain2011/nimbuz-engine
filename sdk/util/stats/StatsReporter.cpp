/*
 * NimbusStream SDK — Stats Reporter (Implementation)
 * Namespace: nsdk::util
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "StatsReporter.h"

#include <sstream>
#include <iomanip>
#include <algorithm>

namespace nsdk::util
{
    StatsReporter::StatsReporter() = default;

    StatsReporter::~StatsReporter()
    {
        Shutdown();
    }

    void StatsReporter::Init(const Config& config)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Config = config;

        if (config.reportIntervalMs > 0)
        {
            m_Running.store(true);
            m_ReportThread = std::thread(&StatsReporter::ReportLoop, this);
        }
    }

    void StatsReporter::Shutdown()
    {
        m_Running.store(false);
        if (m_ReportThread.joinable())
        {
            m_ReportThread.join();
        }

        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Components.clear();
        m_Clients.clear();
    }

    void StatsReporter::RegisterComponent(ComponentStats::Ptr stats)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Components.push_back(std::move(stats));
    }

    void StatsReporter::UnregisterComponent(const std::string& name)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Components.erase(
            std::remove_if(m_Components.begin(), m_Components.end(),
                [&name](const ComponentStats::Ptr& s) { return s->GetName() == name; }),
            m_Components.end());
    }

    void StatsReporter::RegisterClient(ClientStats::Ptr stats)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Clients.push_back(std::move(stats));
    }

    void StatsReporter::UnregisterClient(const std::string& clientId)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Clients.erase(
            std::remove_if(m_Clients.begin(), m_Clients.end(),
                [&clientId](const ClientStats::Ptr& s) { return s->GetClientId() == clientId; }),
            m_Clients.end());
    }

    void StatsReporter::SetReportCallback(ReportCallback callback)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Callback = std::move(callback);
    }

    std::string StatsReporter::GenerateJSON() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        std::ostringstream json;
        json << std::fixed << std::setprecision(2);

        json << "{\"components\":[";
        for (size_t i = 0; i < m_Components.size(); ++i)
        {
            if (i > 0) json << ",";
            auto snap = m_Components[i]->GetSnapshot();
            json << "{\"name\":\"" << snap.componentName << "\""
                 << ",\"fps\":" << snap.fps
                 << ",\"avgLatencyMs\":" << snap.avgLatencyMs
                 << ",\"maxLatencyMs\":" << snap.maxLatencyMs
                 << ",\"totalFrames\":" << snap.totalFrames
                 << ",\"droppedFrames\":" << snap.droppedFrames
                 << ",\"bitrateBps\":" << snap.bitrateBps
                 << ",\"uptimeSec\":" << snap.uptimeSeconds
                 << "}";
        }

        json << "],\"clients\":[";
        for (size_t i = 0; i < m_Clients.size(); ++i)
        {
            if (i > 0) json << ",";
            auto snap = m_Clients[i]->GetSnapshot();
            json << "{\"clientId\":\"" << snap.clientId << "\""
                 << ",\"remoteAddress\":\"" << snap.remoteAddress << "\""
                 << ",\"sessionDurationSec\":" << snap.sessionDurationSec
                 << ",\"videoFps\":" << snap.videoFps
                 << ",\"videoBitrateBps\":" << snap.videoBitrateBps
                 << ",\"rttMs\":" << snap.rttMs
                 << ",\"packetLossRate\":" << snap.packetLossRate
                 << ",\"jitterMs\":" << snap.jitterMs
                 << ",\"qualityScore\":" << snap.quality.overall
                 << "}";
        }
        json << "]}";

        return json.str();
    }

    std::string StatsReporter::GeneratePrometheus() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        std::ostringstream prom;
        const auto& prefix = m_Config.prometheusPrefix;

        for (const auto& comp : m_Components)
        {
            auto snap = comp->GetSnapshot();
            std::string name = snap.componentName;
            // Replace non-alphanumeric chars with underscore for Prometheus
            std::replace_if(name.begin(), name.end(),
                [](char c) { return !std::isalnum(c); }, '_');

            prom << prefix << "component_fps{component=\"" << name << "\"} " << snap.fps << "\n";
            prom << prefix << "component_latency_ms{component=\"" << name << "\"} " << snap.avgLatencyMs << "\n";
            prom << prefix << "component_frames_total{component=\"" << name << "\"} " << snap.totalFrames << "\n";
            prom << prefix << "component_frames_dropped{component=\"" << name << "\"} " << snap.droppedFrames << "\n";
            prom << prefix << "component_bitrate_bps{component=\"" << name << "\"} " << snap.bitrateBps << "\n";
        }

        for (const auto& client : m_Clients)
        {
            auto snap = client->GetSnapshot();
            prom << prefix << "client_quality{client=\"" << snap.clientId << "\"} " << snap.quality.overall << "\n";
            prom << prefix << "client_rtt_ms{client=\"" << snap.clientId << "\"} " << snap.rttMs << "\n";
            prom << prefix << "client_packet_loss{client=\"" << snap.clientId << "\"} " << snap.packetLossRate << "\n";
            prom << prefix << "client_video_fps{client=\"" << snap.clientId << "\"} " << snap.videoFps << "\n";
        }

        return prom.str();
    }

    std::string StatsReporter::GenerateSummary() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        std::ostringstream summary;
        summary << std::fixed << std::setprecision(1);

        summary << "Components: " << m_Components.size() << " | Clients: " << m_Clients.size() << "\n";

        for (const auto& comp : m_Components)
        {
            auto snap = comp->GetSnapshot();
            summary << "  [" << snap.componentName << "] "
                    << snap.fps << " fps, "
                    << snap.avgLatencyMs << " ms avg, "
                    << snap.totalFrames << " frames total\n";
        }

        for (const auto& client : m_Clients)
        {
            auto snap = client->GetSnapshot();
            summary << "  [" << snap.clientId << "] "
                    << "quality=" << snap.quality.overall
                    << " rtt=" << snap.rttMs << "ms"
                    << " loss=" << (snap.packetLossRate * 100.0) << "%\n";
        }

        return summary.str();
    }

    void StatsReporter::ReportLoop()
    {
        while (m_Running.load())
        {
            std::this_thread::sleep_for(
                std::chrono::milliseconds(m_Config.reportIntervalMs));

            if (!m_Running.load()) break;

            ReportCallback cb;
            {
                std::lock_guard<std::recursive_mutex> lock(m_Guard);
                cb = m_Callback;
            }

            if (cb)
            {
                std::string json = GenerateJSON();
                cb(json);
            }
        }
    }

} // namespace nsdk::util

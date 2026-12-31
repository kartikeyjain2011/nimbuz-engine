/*
 * NimbusStream SDK — Client Stats Manager
 *
 * AMD ref: sdk/util/stats/ClientStatsManager.cpp
 * Namespace: nsdk::util
 *
 * Collects rolling averages of latency metrics and periodically
 * sends a snapshot to the server for QoS adaptation.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "ClientStatsManager.h"

#include <numeric>
#include <algorithm>

namespace nsdk::util
{

// ── ValueAverage ─────────────────────────────────────────────────────────────

void ClientStatsManager::ValueAverage::Add(float value)
{
    m_Values.push_back(value);
    if (m_Values.size() > MAX_HISTORY)
    {
        m_Values.pop_front();
    }
}

float ClientStatsManager::ValueAverage::GetAverage() const
{
    if (m_Values.empty()) return 0.0f;
    float sum = std::accumulate(m_Values.begin(), m_Values.end(), 0.0f);
    return sum / static_cast<float>(m_Values.size());
}

void ClientStatsManager::ValueAverage::Clear()
{
    m_Values.clear();
}

// ── ClientStatsManager ───────────────────────────────────────────────────────

ClientStatsManager::ClientStatsManager()
    : m_StartTime(Clock::now())
{
}

void ClientStatsManager::SetTransport(transport_common::ClientTransport* transport)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    m_Transport = transport;
}

void ClientStatsManager::Init()
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    Clear();
    m_StartTime = Clock::now();
}

void ClientStatsManager::Clear()
{
    m_FullLatencyHistory.Clear();
    m_ClientLatencyHistory.Clear();
    m_ServerLatencyHistory.Clear();
    m_EncoderLatencyHistory.Clear();
    m_DecoderLatencyHistory.Clear();
    m_DecryptHistory.Clear();
    m_AVDesyncHistory.Clear();
    m_FrameDurationHistory.Clear();
    m_DecoderQueueTimes.clear();
    m_LastFrameTime = 0;
    m_LastSendStatsTime = 0;
}

void ClientStatsManager::IncrementDecoderQueueDepth(npts pts)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    auto now = std::chrono::duration_cast<std::chrono::microseconds>(
        Clock::now() - m_StartTime).count();
    m_DecoderQueueTimes[pts] = now;
}

void ClientStatsManager::DecrementDecoderQueueDepth(npts pts)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    auto it = m_DecoderQueueTimes.find(pts);
    if (it != m_DecoderQueueTimes.end())
    {
        auto now = std::chrono::duration_cast<std::chrono::microseconds>(
            Clock::now() - m_StartTime).count();
        float decoderLatency = static_cast<float>(now - it->second) / 1000.0f;  // ms
        m_DecoderLatencyHistory.Add(decoderLatency);
        m_DecoderQueueTimes.erase(it);
    }
}

void ClientStatsManager::UpdateFullLatencyAndFramerate(npts fullLatencyPts)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    float fullLatencyMs = static_cast<float>(fullLatencyPts) / 10000.0f;
    m_FullLatencyHistory.Add(fullLatencyMs);

    auto now = std::chrono::duration_cast<std::chrono::microseconds>(
        Clock::now() - m_StartTime).count();
    if (m_LastFrameTime > 0)
    {
        float frameDurationMs = static_cast<float>(now - m_LastFrameTime) / 1000.0f;
        m_FrameDurationHistory.Add(frameDurationMs);
    }
    m_LastFrameTime = now;
}

void ClientStatsManager::UpdateClientLatency(npts clientLatencyPts)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    m_ClientLatencyHistory.Add(static_cast<float>(clientLatencyPts) / 10000.0f);
}

void ClientStatsManager::UpdateServerLatency(npts serverLatencyPts)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    m_ServerLatencyHistory.Add(static_cast<float>(serverLatencyPts) / 10000.0f);
}

void ClientStatsManager::UpdateEncoderLatency(npts encoderLatencyPts)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    m_EncoderLatencyHistory.Add(static_cast<float>(encoderLatencyPts) / 10000.0f);
}

void ClientStatsManager::UpdateDecoderLatency(npts decoderLatencyPts)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    m_DecoderLatencyHistory.Add(static_cast<float>(decoderLatencyPts) / 10000.0f);
}

void ClientStatsManager::UpdateAudioStatistics(npts avDesync)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    m_AVDesyncHistory.Add(static_cast<float>(avDesync) / 10000.0f);
}

void ClientStatsManager::UpdateDecryptStatistics(npts decrypt)
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);
    m_DecryptHistory.Add(static_cast<float>(decrypt) / 10000.0f);
}

void ClientStatsManager::SendStatistics()
{
    std::lock_guard<std::recursive_mutex> lock(m_Guard);

    if (m_Transport == nullptr) return;

    // AMD pattern: send stats every ~1 second
    auto now = std::chrono::duration_cast<std::chrono::microseconds>(
        Clock::now() - m_StartTime).count();
    if (m_LastSendStatsTime > 0 && (now - m_LastSendStatsTime) < 1'000'000)
    {
        return;  // Not time yet
    }
    m_LastSendStatsTime = now;

    float frameDuration = m_FrameDurationHistory.GetAverage();
    float framerate = (frameDuration > 0.0f) ? (1000.0f / frameDuration) : 0.0f;

    StatsSnapshotImpl snapshot(
        m_FullLatencyHistory.GetAverage(),
        m_ClientLatencyHistory.GetAverage(),
        m_ServerLatencyHistory.GetAverage(),
        m_EncoderLatencyHistory.GetAverage(),
        0.0f,  // network latency (computed from full - client - server)
        m_DecoderLatencyHistory.GetAverage(),
        m_DecryptHistory.GetAverage(),
        static_cast<int32_t>(m_DecoderQueueTimes.size()),
        m_AVDesyncHistory.GetAverage(),
        framerate);

    m_Transport->SendStats(transport_common::DEFAULT_STREAM, snapshot);
}

} // namespace nsdk::util

/*
 * NimbusStream SDK — Network Bandwidth Estimator
 * AMD ref: sdk/util/QoS/ (bandwidth estimation)
 * Namespace: nsdk::util
 *
 * Estimates available network bandwidth using TWCC-style feedback
 * and inter-arrival time analysis. Feeds into QoSController for
 * adaptive bitrate decisions.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <cstdint>
#include <mutex>
#include <memory>
#include <deque>
#include <chrono>

namespace nsdk::util
{
    class BandwidthEstimator
    {
    public:
        typedef std::shared_ptr<BandwidthEstimator> Ptr;

        struct Config
        {
            int64_t     windowUs            = 1'000'000;    // 1s estimation window
            double      smoothingFactor     = 0.9;          // EMA smoothing
            int64_t     minBandwidthBps     = 100'000;      // 100 Kbps floor
            int64_t     maxBandwidthBps     = 100'000'000;  // 100 Mbps ceiling
        };

        struct Estimate
        {
            int64_t     bandwidthBps        = 0;
            int64_t     smoothedBps         = 0;
            double      lossRate            = 0.0;
            double      avgRttMs            = 0.0;
            int64_t     timestampUs         = 0;
        };

        BandwidthEstimator();
        ~BandwidthEstimator();

        void Init(const Config& config);
        void Reset();

        /// Record a sent packet.
        void OnPacketSent(uint32_t seqNum, size_t sizeBytes, int64_t sendTimeUs);

        /// Record a received acknowledgment (TWCC feedback).
        void OnPacketAcked(uint32_t seqNum, int64_t recvTimeUs);

        /// Record a packet loss.
        void OnPacketLost(uint32_t seqNum);

        /// Record an RTT measurement.
        void OnRttMeasurement(double rttMs);

        /// Get the current bandwidth estimate.
        Estimate GetEstimate() const;

        /// Get the smoothed bandwidth in bits per second.
        int64_t GetBandwidthBps() const;

    private:
        struct PacketRecord
        {
            uint32_t    seqNum;
            size_t      sizeBytes;
            int64_t     sendTimeUs;
            int64_t     recvTimeUs;
            bool        acked;
            bool        lost;
        };

        void UpdateEstimate();

        Config                      m_Config;
        std::deque<PacketRecord>    m_Packets;
        int64_t                     m_EstimateBps       = 0;
        double                      m_SmoothedBps       = 0.0;
        double                      m_LossRate          = 0.0;
        double                      m_AvgRttMs          = 0.0;
        uint64_t                    m_TotalSent         = 0;
        uint64_t                    m_TotalAcked        = 0;
        uint64_t                    m_TotalLost         = 0;
        mutable std::recursive_mutex          m_Guard;
    };

} // namespace nsdk::util

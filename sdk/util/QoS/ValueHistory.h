/*
 * NimbusStream SDK — Value History + Value Average
 * AMD ref: sdk/util/QoS/ValueHistory.h (ssdk::util::ValueHistory + ValueAverage)
 * Namespace: nsdk::util
 *
 * ValueHistory: Sliding-window average over the last N samples.
 *   AMD uses amf_pts for timestamps — we use int64_t microseconds.
 *
 * ValueAverage: Running average that can be cleared (AMD 1:1 clone).
 *   Used for per-interval stats aggregation (e.g., average RTT over a
 *   reporting period). GetAverageAndClear() returns the average and resets.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include <list>
#include <cstddef>
#include <cstdint>

namespace nsdk::util
{
    /// Sliding-window average over the last N samples.
    /// AMD 1:1 clone of ssdk::util::ValueHistory<T, Size>.
    template <typename T, size_t Size>
    class ValueHistory
    {
    public:
        ValueHistory() : m_HistorySize(Size) {}

        void AddValue(T val, int64_t time)
        {
            if (time > m_LastUpdateTime)
            {
                T accum = 0;
                m_History.push_back(val);

                size_t len = m_History.size();
                for (T cur : m_History)
                {
                    accum += cur;
                }
                T newFloatingAvg = accum / static_cast<T>(len);
                m_Trend = newFloatingAvg - m_FloatingAvg;
                m_FloatingAvg = newFloatingAvg;
                if (len > m_HistorySize && len > 1)
                {
                    m_History.pop_front();
                }

                m_LastUpdateTime = time;
            }
        }

        inline T GetAverage() const noexcept { return m_FloatingAvg; }
        inline T GetTrend() const noexcept { return m_Trend; }
        inline int64_t GetLastUpdateTime() const noexcept { return m_LastUpdateTime; }
        void Clear() noexcept { m_History.clear(); m_FloatingAvg = 0; m_Trend = 0; }
        bool IsHistoryFull() const noexcept { return m_History.size() >= m_HistorySize; }
        bool IsEmpty() const noexcept { return m_History.empty(); }

    private:
        std::list<T>    m_History;
        size_t          m_HistorySize;
        T               m_FloatingAvg   = 0;
        T               m_Trend         = 0;
        int64_t         m_LastUpdateTime = 0;
    };

    /// Running average with clear-on-read.
    /// AMD 1:1 clone of ssdk::util::ValueAverage<T>.
    /// Used for per-interval stats aggregation (e.g., average RTT, jitter
    /// over a reporting period). GetAverageAndClear() returns the average
    /// and resets the accumulator for the next interval.
    template <typename T>
    class ValueAverage
    {
    public:
        void Add(T value)
        {
            m_RunningSum += value;
            m_Count++;
        }

        void Clear()
        {
            m_RunningSum = T{};
            m_Count = 0;
        }

        float GetAverageAndClear()
        {
            if (m_Count == 0)
            {
                return 0.0f;
            }
            float avg = static_cast<float>(m_RunningSum) / m_Count;
            Clear();
            return avg;
        }

        float GetCurrentAverage() const
        {
            return m_Count > 0 ? static_cast<float>(m_RunningSum) / m_Count : 0.0f;
        }

        size_t GetCount() const noexcept { return m_Count; }

    private:
        T       m_RunningSum = T{};
        size_t  m_Count      = 0;
    };

} // namespace nsdk::util

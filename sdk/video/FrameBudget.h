#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace nsdk::video
{
    // Decides when to skip a captured frame because the encoder is over its
    // bitrate target.
    //
    // CBR cannot go below what the picture costs at the codec's highest QP. On
    // detail that does not compress, NVENC sent 114 Mbps against a 1 Mbps target
    // and the stream never recovered. Skipping before the encode lowers the frame
    // rate instead, and with an infinite GOP it leaves the references intact.
    //
    // OnEncoded runs on the output thread, the rest on the capture thread.
    class FrameBudget
    {
    public:
        // How far the encoder may run ahead of its target. One key frame, or a
        // short burst, must fit without costing frames.
        static constexpr int64_t kAllowedDebtUs = 150000;
        // CBR lands within a few percent of its target; that is not an overrun.
        static constexpr double kTolerance = 1.05;

        void Reset()
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            m_DebtBits = 0.0;
            m_LastUs = 0;
        }

        void OnEncoded(size_t bytes)
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            m_DebtBits += static_cast<double>(bytes) * 8.0;
        }

        bool ShouldSkip(int64_t targetBps, int64_t nowUs)
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            const int64_t elapsedUs = m_LastUs == 0 ? 0 : std::max<int64_t>(0, nowUs - m_LastUs);
            m_LastUs = nowUs;
            if (targetBps <= 0)
            {
                m_DebtBits = 0.0;
                return false;
            }
            const double bitsPerUs = static_cast<double>(targetBps) / 1e6;
            m_DebtBits = std::max(0.0, m_DebtBits - bitsPerUs * kTolerance * static_cast<double>(elapsedUs));
            return m_DebtBits > bitsPerUs * static_cast<double>(kAllowedDebtUs);
        }

    private:
        std::mutex m_Mutex;
        double     m_DebtBits = 0.0;
        int64_t    m_LastUs = 0;
    };
}

/*
 * NimbusStream SDK — PCM Audio Encoder (Passthrough)
 * AMD ref: sdk/audio/encoders/AudioEncoderPCM.h (ssdk::audio::AudioEncoderPCM)
 * Namespace: nsdk::audio
 *
 * AMD's AudioEncoderPCM is a passthrough "encoder" that queues raw PCM
 * buffers without compression. Used when uncompressed audio is acceptable
 * (e.g. LAN streaming or loopback testing).
 *
 * AMD pattern: SubmitInput queues buffers, QueryOutput dequeues them.
 * Drain() sets a draining flag — SubmitInput rejects new data,
 * QueryOutput returns EOF_REACHED when queue empties during drain.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "AudioEncodeEngine.h"
#include <vector>
#include <mutex>
#include <deque>

namespace nsdk::audio
{
    class PCMEncoder final : public AudioEncodeEngine
    {
    public:
        PCMEncoder();
        ~PCMEncoder() override;

        Result Init(int32_t channels, int32_t layout, int32_t samplingRate, int32_t bitrate) override;
        void Terminate() override;

        Result SubmitInput(const uint8_t* data, size_t dataSize, int64_t pts, int64_t duration) override;
        Result QueryOutput(std::vector<uint8_t>& outputData, int64_t& pts, int64_t& duration) override;
        Result Flush() override;
        Result Drain() override;

        Result GetExtraData(std::vector<uint8_t>& extraData) const override;

        const char* GetCodecName() const noexcept override;
        const char* GetCodecID() const noexcept override;

    private:
        struct PCMPacket
        {
            std::vector<uint8_t>    data;
            int64_t                 pts         = 0;
            int64_t                 duration    = 0;
        };

        mutable std::recursive_mutex          m_Guard;
        std::deque<PCMPacket>       m_Queue;
        bool                        m_Initialized   = false;
        bool                        m_Draining      = false;
    };

} // namespace nsdk::audio

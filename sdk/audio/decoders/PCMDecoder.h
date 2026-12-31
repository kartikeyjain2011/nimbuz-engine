/*
 * NimbusStream SDK — PCM Audio Decoder (Passthrough)
 * AMD ref: sdk/audio/decoders/AudioDecoderPCM.h (ssdk::audio::AudioDecoderPCM)
 * Namespace: nsdk::audio
 *
 * Passthrough "decoder" for raw PCM data. Queues incoming buffers
 * and returns them unmodified. Used when audio is sent uncompressed.
 *
 * AMD pattern: Drain() sets m_Draining flag, SubmitInput rejects new data
 * during drain, QueryOutput returns EOF_REACHED when queue empties.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "AudioDecodeEngine.h"
#include <vector>
#include <mutex>
#include <deque>

namespace nsdk::audio
{
    class PCMDecoder final : public AudioDecodeEngine
    {
    public:
        PCMDecoder();
        ~PCMDecoder() override;

        Result Init(NAudioFormat format, int32_t channels, int32_t layout,
                    int32_t samplingRate, const uint8_t* initBlock, size_t initBlockSize) override;
        void Terminate() override;

        Result SubmitInput(const uint8_t* data, size_t dataSize, int64_t pts, int64_t duration) override;
        Result QueryOutput(std::vector<uint8_t>& outputData, int64_t& pts, int64_t& duration) override;
        Result Flush() override;
        Result Drain() override;

        const char* GetCodecName() const noexcept override;

    private:
        struct PCMFrame
        {
            std::vector<uint8_t>    data;
            int64_t                 pts         = 0;
            int64_t                 duration    = 0;
        };

        mutable std::recursive_mutex          m_Guard;
        std::deque<PCMFrame>        m_Queue;
        bool                        m_Initialized   = false;
        bool                        m_Draining      = false;
    };

} // namespace nsdk::audio

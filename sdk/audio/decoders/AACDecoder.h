/*
 * NimbusStream SDK — AAC Audio Decoder
 * AMD ref: sdk/audio/decoders/AMFAudioDecoder.h + AudioDecoderAAC.h
 *          (ssdk::audio::AMFAudioDecoder + AudioDecoderAAC)
 * Namespace: nsdk::audio
 *
 * AMD wraps AAC decoding via FFmpeg's AMF component pipeline.
 * NimbusStream uses FDK-AAC (Fraunhofer) directly:
 *   - aacDecoder_Open(TT_MP4_RAW, 1)
 *   - aacDecoder_ConfigRaw() with AudioSpecificConfig
 *   - aacDecoder_Fill() + aacDecoder_DecodeFrame()
 *   - Output: interleaved S16 PCM
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "AudioDecodeEngine.h"
#include <fdk-aac/aacdecoder_lib.h>
#include <vector>
#include <mutex>
#include <deque>

namespace nsdk::audio
{
    class AACDecoder final : public AudioDecodeEngine
    {
    public:
        AACDecoder();
        ~AACDecoder() override;

        Result Init(NAudioFormat format, int32_t channels, int32_t layout,
                    int32_t samplingRate, const uint8_t* initBlock, size_t initBlockSize) override;
        void Terminate() override;

        Result SubmitInput(const uint8_t* data, size_t dataSize, int64_t pts, int64_t duration) override;
        Result QueryOutput(std::vector<uint8_t>& outputData, int64_t& pts, int64_t& duration) override;
        Result Flush() override;
        Result Drain() override;

        const char* GetCodecName() const noexcept override;

    private:
        struct DecodedFrame
        {
            std::vector<uint8_t>    data;
            int64_t                 pts         = 0;
            int64_t                 duration    = 0;
        };

        mutable std::recursive_mutex              m_Guard;
        HANDLE_AACDECODER               m_AACDecoder    = nullptr;
        bool                            m_Initialized   = false;

        // AAC-LC frame size (1024 samples per channel)
        int32_t                         m_FrameSamples  = 1024;

        // Output queue
        std::deque<DecodedFrame>        m_OutputQueue;

        // Decode output buffer (max 8 channels * 2048 samples * 2 bytes)
        static constexpr size_t         MAX_DECODE_BUF  = 8 * 2048 * sizeof(int16_t);
    };

} // namespace nsdk::audio

/*
 * NimbusStream SDK — Opus Audio Decoder
 * AMD ref: sdk/audio/decoders/AMFAudioDecoder.h + AudioDecoderOPUS.h
 *          (ssdk::audio::AMFAudioDecoder + AudioDecoderOPUS)
 * Namespace: nsdk::audio
 *
 * AMD wraps Opus decoding via FFmpeg's AMF component pipeline.
 * NimbusStream uses libopus directly:
 *   - opus_decoder_create(sampleRate, channels)
 *   - opus_decode_float() for F32 output, opus_decode() for S16 output
 *   - PLC (Packet Loss Concealment): pass nullptr data to opus_decode
 *   - FEC (Forward Error Correction): decode with fec=1 flag
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "AudioDecodeEngine.h"
#include <opus/opus.h>
#include <vector>
#include <mutex>
#include <deque>

namespace nsdk::audio
{
    class OpusDecoder final : public AudioDecodeEngine
    {
    public:
        OpusDecoder();
        ~OpusDecoder() override;

        Result Init(NAudioFormat format, int32_t channels, int32_t layout,
                    int32_t samplingRate, const uint8_t* initBlock, size_t initBlockSize) override;
        void Terminate() override;

        Result SubmitInput(const uint8_t* data, size_t dataSize, int64_t pts, int64_t duration) override;
        Result QueryOutput(std::vector<uint8_t>& outputData, int64_t& pts, int64_t& duration) override;
        Result Flush() override;
        Result Drain() override;

        const char* GetCodecName() const noexcept override;

        // PLC: generate concealment frame when packet is lost
        Result GeneratePLC(int64_t pts, int64_t duration);

    private:
        struct DecodedFrame
        {
            std::vector<uint8_t>    data;
            int64_t                 pts         = 0;
            int64_t                 duration    = 0;
        };

        mutable std::recursive_mutex          m_Guard;
        ::OpusDecoder*              m_Decoder       = nullptr;
        bool                        m_Initialized   = false;

        // Frame size in samples per channel (960 for 20ms @ 48kHz)
        int32_t                     m_FrameSamples  = 960;

        // Output queue
        std::deque<DecodedFrame>    m_OutputQueue;

        // Whether to use FEC on next decode
        bool                        m_UseFEC        = true;

        // Previous packet stored for FEC decoding
        std::vector<uint8_t>        m_PrevPacket;
    };

} // namespace nsdk::audio

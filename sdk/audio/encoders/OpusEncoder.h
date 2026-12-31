/*
 * NimbusStream SDK — Opus Audio Encoder
 * AMD ref: sdk/audio/encoders/AMFAudioEncoder.h + AudioEncoderOPUS.h
 *          (ssdk::audio::AMFAudioEncoder + AudioEncoderOPUS)
 * Namespace: nsdk::audio
 *
 * AMD wraps Opus encoding via FFmpeg's AMF component pipeline:
 *   AMFAudioEncoder → loads FFmpeg audio encoder component → AudioEncoderOPUS
 *   sets codec ID to CODEC_OPUS_FFMPEG_ID (86076).
 *
 * NimbusStream uses libopus directly for lower latency and finer control:
 *   - opus_encoder_create() with OPUS_APPLICATION_RESTRICTED_LOWDELAY
 *   - opus_encode_float() for F32 input, opus_encode() for S16 input
 *   - FEC (opus_encoder_ctl OPUS_SET_INBAND_FEC), DTX, CBR, complexity
 *   - Dynamic bitrate via opus_encoder_ctl(OPUS_SET_BITRATE)
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "AudioEncodeEngine.h"
#include <opus/opus.h>
#include <vector>
#include <mutex>
#include <deque>

namespace nsdk::audio
{
    class OpusEncoder final : public AudioEncodeEngine
    {
    public:
        OpusEncoder();
        ~OpusEncoder() override;

        Result Init(int32_t channels, int32_t layout, int32_t samplingRate, int32_t bitrate) override;
        void Terminate() override;

        Result SubmitInput(const uint8_t* data, size_t dataSize, int64_t pts, int64_t duration) override;
        Result QueryOutput(std::vector<uint8_t>& outputData, int64_t& pts, int64_t& duration) override;
        Result Flush() override;
        Result Drain() override;

        Result GetExtraData(std::vector<uint8_t>& extraData) const override;

        const char* GetCodecName() const noexcept override;
        const char* GetCodecID() const noexcept override;

        Result UpdateBitrate(int32_t bitrate) override;

        // Opus-specific configuration
        void SetComplexity(int32_t complexity);
        void SetFEC(bool enable);
        void SetDTX(bool enable);
        void SetCBR(bool enable);
        void SetPacketLossPercent(int32_t percent);

    private:
        // Encode one frame of PCM data into an Opus packet
        Result EncodeFrame(const float* pcmFloat, const int16_t* pcmS16, int32_t frameSamples,
                           std::vector<uint8_t>& outPacket);

        struct EncodedPacket
        {
            std::vector<uint8_t>    data;
            int64_t                 pts         = 0;
            int64_t                 duration    = 0;
        };

        mutable std::recursive_mutex          m_Guard;
        ::OpusEncoder*              m_Encoder       = nullptr;
        bool                        m_Initialized   = false;

        // Frame accumulation buffer (Opus requires exact frame sizes)
        std::vector<uint8_t>        m_AccumBuffer;
        size_t                      m_AccumOffset   = 0;
        int64_t                     m_AccumPts      = 0;

        // Output queue
        std::deque<EncodedPacket>   m_OutputQueue;

        // Frame size in samples per channel (960 for 20ms @ 48kHz)
        int32_t                     m_FrameSamples  = 960;

        // Opus configuration
        int32_t                     m_Complexity    = 10;
        bool                        m_EnableFEC     = true;
        bool                        m_EnableDTX     = false;
        bool                        m_UseCBR        = true;
        int32_t                     m_PacketLoss    = 5;    // Expected packet loss %
        int32_t                     m_Lookahead     = 0;    // Cached from OPUS_GET_LOOKAHEAD
    };

} // namespace nsdk::audio

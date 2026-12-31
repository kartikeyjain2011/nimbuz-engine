/*
 * NimbusStream SDK — AAC Audio Encoder
 * AMD ref: sdk/audio/encoders/AMFAudioEncoder.h + AudioEncoderAAC.h
 *          (ssdk::audio::AMFAudioEncoder + AudioEncoderAAC)
 * Namespace: nsdk::audio
 *
 * AMD wraps AAC encoding via FFmpeg's AMF component pipeline.
 * NimbusStream uses FDK-AAC (Fraunhofer) directly:
 *   - aacEncOpen() / aacEncClose()
 *   - aacEncoder_SetParam() for AOT, bitrate, channels, sample rate
 *   - aacEncEncode() for encoding PCM → AAC-LC
 *   - aacEncInfo() for AudioSpecificConfig extradata
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "AudioEncodeEngine.h"
#include <fdk-aac/aacenc_lib.h>
#include <vector>
#include <mutex>
#include <deque>

namespace nsdk::audio
{
    class AACEncoder final : public AudioEncodeEngine
    {
    public:
        AACEncoder();
        ~AACEncoder() override;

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

    private:
        struct EncodedPacket
        {
            std::vector<uint8_t>    data;
            int64_t                 pts         = 0;
            int64_t                 duration    = 0;
        };

        mutable std::recursive_mutex          m_Guard;
        HANDLE_AACENCODER           m_AACEncoder    = nullptr;
        bool                        m_Initialized   = false;

        // FDK-AAC frame size (1024 samples per channel for AAC-LC)
        int32_t                     m_FrameSamples  = 1024;

        // Accumulation buffer for frame alignment
        std::vector<int16_t>        m_AccumBuffer;
        size_t                      m_AccumSamples  = 0;    // Total interleaved samples accumulated
        int64_t                     m_AccumPts      = 0;

        // Output queue
        std::deque<EncodedPacket>   m_OutputQueue;

        // AudioSpecificConfig from aacEncInfo
        std::vector<uint8_t>        m_ASC;
    };

} // namespace nsdk::audio

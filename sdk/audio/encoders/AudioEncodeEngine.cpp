/*
 * NimbusStream SDK — Abstract Audio Encode Engine (Implementation)
 * AMD ref: sdk/audio/encoders/AudioEncodeEngine.cpp (ssdk::audio)
 * Namespace: nsdk::audio
 *
 * Base Init stores parameters, UpdateBitrate updates m_Bitrate.
 * Concrete encoders override Init to create their codec instances.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "AudioEncodeEngine.h"

namespace nsdk::audio
{
    Result AudioEncodeEngine::Init(int32_t channels, int32_t layout, int32_t samplingRate, int32_t bitrate)
    {
        m_Channels = channels;
        m_Layout = layout;
        m_SamplingRate = samplingRate;
        m_Bitrate = bitrate;
        return Result::OK;
    }

    Result AudioEncodeEngine::UpdateBitrate(int32_t bitrate)
    {
        m_Bitrate = bitrate;
        return Result::OK;
    }

} // namespace nsdk::audio

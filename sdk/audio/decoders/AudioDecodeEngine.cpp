/*
 * NimbusStream SDK — Abstract Audio Decode Engine (Implementation)
 * AMD ref: sdk/audio/decoders/AudioDecodeEngine.cpp (ssdk::audio)
 * Namespace: nsdk::audio
 *
 * Base Init stores parameters. Concrete decoders override to create
 * their codec instances (OpusDecoder, AACDecoder, PCMDecoder).
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "AudioDecodeEngine.h"

namespace nsdk::audio
{
    Result AudioDecodeEngine::Init(NAudioFormat format, int32_t channels, int32_t layout,
                                    int32_t samplingRate, const uint8_t* initBlock, size_t initBlockSize)
    {
        m_Format = format;
        m_Channels = channels;
        m_Layout = layout;
        m_SamplingRate = samplingRate;
        return Result::OK;
    }

} // namespace nsdk::audio

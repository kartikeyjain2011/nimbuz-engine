/*
 * NimbusStream SDK — Opus Audio Encoder (Implementation)
 * AMD ref: sdk/audio/encoders/AMFAudioEncoder.cpp + AudioEncoderOPUS.cpp
 * Namespace: nsdk::audio
 *
 * Uses libopus directly:
 *   - opus_encoder_create(sampleRate, channels, OPUS_APPLICATION_RESTRICTED_LOWDELAY)
 *   - opus_encode_float() for F32 PCM input
 *   - opus_encode() for S16 PCM input
 *   - Frame accumulation: Opus requires exact frame sizes (960 samples @ 48kHz/20ms)
 *   - FEC, DTX, CBR, complexity all configured via opus_encoder_ctl()
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "OpusEncoder.h"
#include <cstring>
#include <algorithm>
#include <cassert>

namespace nsdk::audio
{
    OpusEncoder::OpusEncoder()
    {
        m_Format = NAudioFormat::FLT;   // Default: float input
    }

    OpusEncoder::~OpusEncoder()
    {
        Terminate();
    }

    Result OpusEncoder::Init(int32_t channels, int32_t layout, int32_t samplingRate, int32_t bitrate)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_Initialized)
        {
            // Internal cleanup without re-locking
            if (m_Encoder != nullptr)
            {
                opus_encoder_destroy(m_Encoder);
                m_Encoder = nullptr;
            }
            m_AccumBuffer.clear();
            m_AccumOffset = 0;
            m_OutputQueue.clear();
            m_Initialized = false;
        }

        // Opus supports 8000, 12000, 16000, 24000, 48000 Hz
        // For cloud gaming, 48000 is standard
        if (samplingRate != 8000 && samplingRate != 12000 &&
            samplingRate != 16000 && samplingRate != 24000 && samplingRate != 48000)
        {
            return Result::INVALID_ARG;
        }

        // Opus supports 1 or 2 channels
        if (channels < 1 || channels > 2)
        {
            return Result::INVALID_ARG;
        }

        // Store base parameters
        Result baseResult = AudioEncodeEngine::Init(channels, layout, samplingRate, bitrate);
        if (baseResult != Result::OK)
        {
            return baseResult;
        }

        // Create Opus encoder
        // OPUS_APPLICATION_RESTRICTED_LOWDELAY: lowest latency, no lookahead
        // This is optimal for cloud gaming where latency matters more than quality
        int opusError = 0;
        m_Encoder = opus_encoder_create(samplingRate, channels, OPUS_APPLICATION_RESTRICTED_LOWDELAY, &opusError);
        if (opusError != OPUS_OK || m_Encoder == nullptr)
        {
            m_Encoder = nullptr;
            return Result::FAIL;
        }

        // Configure encoder via CTL calls
        opus_encoder_ctl(m_Encoder, OPUS_SET_BITRATE(bitrate > 0 ? bitrate : OPUS_AUTO));
        opus_encoder_ctl(m_Encoder, OPUS_SET_COMPLEXITY(m_Complexity));
        opus_encoder_ctl(m_Encoder, OPUS_SET_SIGNAL(OPUS_SIGNAL_MUSIC));
        opus_encoder_ctl(m_Encoder, OPUS_SET_INBAND_FEC(m_EnableFEC ? 1 : 0));
        opus_encoder_ctl(m_Encoder, OPUS_SET_DTX(m_EnableDTX ? 1 : 0));
        opus_encoder_ctl(m_Encoder, OPUS_SET_VBR(m_UseCBR ? 0 : 1));
        opus_encoder_ctl(m_Encoder, OPUS_SET_PACKET_LOSS_PERC(m_PacketLoss));

        // Calculate frame size: 20ms at the given sample rate
        m_FrameSamples = samplingRate * DEFAULT_FRAME_SIZE_MS / 1000;

        // Allocate accumulation buffer for one frame
        // Size = frameSamples * channels * sizeof(float) for F32 format
        size_t bytesPerSample = (m_Format == NAudioFormat::S16) ? sizeof(int16_t) : sizeof(float);
        size_t frameBytes = static_cast<size_t>(m_FrameSamples) * channels * bytesPerSample;
        m_AccumBuffer.resize(frameBytes, 0);
        m_AccumOffset = 0;
        m_AccumPts = 0;

        m_OutputQueue.clear();
        m_Initialized = true;
        m_Format = NAudioFormat::FLT;   // Opus prefers float input

        // Cache lookahead for OpusHead extradata
        opus_encoder_ctl(m_Encoder, OPUS_GET_LOOKAHEAD(&m_Lookahead));

        return Result::OK;
    }

    void OpusEncoder::Terminate()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (m_Encoder != nullptr)
        {
            opus_encoder_destroy(m_Encoder);
            m_Encoder = nullptr;
        }
        m_AccumBuffer.clear();
        m_AccumOffset = 0;
        m_OutputQueue.clear();
        m_Initialized = false;
    }

    Result OpusEncoder::SubmitInput(const uint8_t* data, size_t dataSize, int64_t pts, int64_t duration)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (!m_Initialized || m_Encoder == nullptr)
        {
            return Result::NOT_INITIALIZED;
        }
        if (data == nullptr || dataSize == 0)
        {
            return Result::INVALID_ARG;
        }

        size_t bytesPerSample = (m_Format == NAudioFormat::S16) ? sizeof(int16_t) : sizeof(float);
        size_t frameBytes = static_cast<size_t>(m_FrameSamples) * m_Channels * bytesPerSample;
        size_t offset = 0;

        // If accumulation buffer is empty, record the PTS of the first sample
        if (m_AccumOffset == 0)
        {
            m_AccumPts = pts;
        }

        while (offset < dataSize)
        {
            // Fill accumulation buffer
            size_t spaceLeft = frameBytes - m_AccumOffset;
            size_t toCopy = std::min(spaceLeft, dataSize - offset);
            std::memcpy(m_AccumBuffer.data() + m_AccumOffset, data + offset, toCopy);
            m_AccumOffset += toCopy;
            offset += toCopy;

            // When we have a full frame, encode it
            if (m_AccumOffset >= frameBytes)
            {
                std::vector<uint8_t> packet;
                Result encResult;

                if (m_Format == NAudioFormat::S16)
                {
                    encResult = EncodeFrame(nullptr, reinterpret_cast<const int16_t*>(m_AccumBuffer.data()),
                                            m_FrameSamples, packet);
                }
                else
                {
                    encResult = EncodeFrame(reinterpret_cast<const float*>(m_AccumBuffer.data()), nullptr,
                                            m_FrameSamples, packet);
                }

                if (encResult == Result::OK && !packet.empty())
                {
                    // Duration of one frame in 100ns units
                    int64_t frameDuration = static_cast<int64_t>(m_FrameSamples) * 10000000LL / m_SamplingRate;

                    EncodedPacket ep;
                    ep.data = std::move(packet);
                    ep.pts = m_AccumPts;
                    ep.duration = frameDuration;
                    m_OutputQueue.push_back(std::move(ep));

                    m_AccumPts += frameDuration;
                }

                m_AccumOffset = 0;
            }
        }

        return Result::OK;
    }

    Result OpusEncoder::QueryOutput(std::vector<uint8_t>& outputData, int64_t& pts, int64_t& duration)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (m_OutputQueue.empty())
        {
            return Result::NEED_MORE_INPUT;
        }

        EncodedPacket& front = m_OutputQueue.front();
        outputData = std::move(front.data);
        pts = front.pts;
        duration = front.duration;
        m_OutputQueue.pop_front();

        return Result::OK;
    }

    Result OpusEncoder::Flush()
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        if (!m_Initialized || m_Encoder == nullptr)
        {
            return Result::NOT_INITIALIZED;
        }

        // If there's partial data in the accumulation buffer, pad with silence and encode
        if (m_AccumOffset > 0)
        {
            size_t bytesPerSample = (m_Format == NAudioFormat::S16) ? sizeof(int16_t) : sizeof(float);
            size_t frameBytes = static_cast<size_t>(m_FrameSamples) * m_Channels * bytesPerSample;

            // Zero-pad the remainder
            std::memset(m_AccumBuffer.data() + m_AccumOffset, 0, frameBytes - m_AccumOffset);

            std::vector<uint8_t> packet;
            Result encResult;

            if (m_Format == NAudioFormat::S16)
            {
                encResult = EncodeFrame(nullptr, reinterpret_cast<const int16_t*>(m_AccumBuffer.data()),
                                        m_FrameSamples, packet);
            }
            else
            {
                encResult = EncodeFrame(reinterpret_cast<const float*>(m_AccumBuffer.data()), nullptr,
                                        m_FrameSamples, packet);
            }

            if (encResult == Result::OK && !packet.empty())
            {
                int64_t frameDuration = static_cast<int64_t>(m_FrameSamples) * 10000000LL / m_SamplingRate;
                EncodedPacket ep;
                ep.data = std::move(packet);
                ep.pts = m_AccumPts;
                ep.duration = frameDuration;
                m_OutputQueue.push_back(std::move(ep));
            }

            m_AccumOffset = 0;
        }

        // Reset Opus encoder state for clean restart
        opus_encoder_ctl(m_Encoder, OPUS_RESET_STATE);

        return Result::OK;
    }

    Result OpusEncoder::Drain()
    {
        return Flush();
    }

    Result OpusEncoder::GetExtraData(std::vector<uint8_t>& extraData) const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        // Opus doesn't require extradata in the same way AAC does.
        // However, for compatibility with the AMD pipeline pattern,
        // we produce an OpusHead-style identification header:
        //   "OpusHead" (8 bytes) + version(1) + channels(1) + pre-skip(2)
        //   + sampleRate(4) + outputGain(2) + channelMapping(1) = 19 bytes
        extraData.resize(19, 0);
        std::memcpy(extraData.data(), "OpusHead", 8);
        extraData[8] = 1;                                                   // Version
        extraData[9] = static_cast<uint8_t>(m_Channels);                    // Channel count

        // Pre-skip: Opus codec delay in samples at 48kHz (cached from Init)
        uint16_t preSkip = static_cast<uint16_t>(m_Lookahead);
        std::memcpy(extraData.data() + 10, &preSkip, 2);                    // Pre-skip (LE)

        uint32_t rate = static_cast<uint32_t>(m_SamplingRate);
        std::memcpy(extraData.data() + 12, &rate, 4);                       // Input sample rate (LE)

        // Output gain = 0, channel mapping = 0 (mono/stereo, no mapping table)
        // Already zeroed by resize

        return Result::OK;
    }

    const char* OpusEncoder::GetCodecName() const noexcept
    {
        return CODEC_OPUS;
    }

    const char* OpusEncoder::GetCodecID() const noexcept
    {
        return CODEC_ID_OPUS;
    }

    Result OpusEncoder::UpdateBitrate(int32_t bitrate)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);

        m_Bitrate = bitrate;
        if (m_Encoder != nullptr)
        {
            opus_encoder_ctl(m_Encoder, OPUS_SET_BITRATE(bitrate > 0 ? bitrate : OPUS_AUTO));
        }
        return Result::OK;
    }

    void OpusEncoder::SetComplexity(int32_t complexity)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_Complexity = std::clamp(complexity, 0, 10);
        if (m_Encoder != nullptr)
        {
            opus_encoder_ctl(m_Encoder, OPUS_SET_COMPLEXITY(m_Complexity));
        }
    }

    void OpusEncoder::SetFEC(bool enable)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_EnableFEC = enable;
        if (m_Encoder != nullptr)
        {
            opus_encoder_ctl(m_Encoder, OPUS_SET_INBAND_FEC(enable ? 1 : 0));
        }
    }

    void OpusEncoder::SetDTX(bool enable)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_EnableDTX = enable;
        if (m_Encoder != nullptr)
        {
            opus_encoder_ctl(m_Encoder, OPUS_SET_DTX(enable ? 1 : 0));
        }
    }

    void OpusEncoder::SetCBR(bool enable)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_UseCBR = enable;
        if (m_Encoder != nullptr)
        {
            // VBR=0 means CBR, VBR=1 means VBR
            opus_encoder_ctl(m_Encoder, OPUS_SET_VBR(enable ? 0 : 1));
        }
    }

    void OpusEncoder::SetPacketLossPercent(int32_t percent)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_PacketLoss = std::clamp(percent, 0, 100);
        if (m_Encoder != nullptr)
        {
            opus_encoder_ctl(m_Encoder, OPUS_SET_PACKET_LOSS_PERC(m_PacketLoss));
        }
    }

    Result OpusEncoder::EncodeFrame(const float* pcmFloat, const int16_t* pcmS16,
                                     int32_t frameSamples, std::vector<uint8_t>& outPacket)
    {
        outPacket.resize(OPUS_MAX_PACKET_SIZE);

        int encodedBytes = 0;
        if (pcmFloat != nullptr)
        {
            encodedBytes = opus_encode_float(m_Encoder, pcmFloat, frameSamples,
                                             outPacket.data(), static_cast<opus_int32>(outPacket.size()));
        }
        else if (pcmS16 != nullptr)
        {
            encodedBytes = opus_encode(m_Encoder, pcmS16, frameSamples,
                                       outPacket.data(), static_cast<opus_int32>(outPacket.size()));
        }
        else
        {
            return Result::INVALID_ARG;
        }

        if (encodedBytes < 0)
        {
            outPacket.clear();
            return Result::FAIL;
        }

        outPacket.resize(static_cast<size_t>(encodedBytes));
        return Result::OK;
    }

} // namespace nsdk::audio

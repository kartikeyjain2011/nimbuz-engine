/*
 * NimbusStream SDK — Statistics Messages
 * AMD ref: messages/service/Stats.cpp (198 lines)
 * Namespace: nsdk::transport_nimbus
 *
 * Statistics: client→server latency report (full, client, server, encoder,
 * decoder, network, encryption, decryption, decoder queue, AV desync, FPS).
 * ServerStat: server→client GPU/CPU stats (clock, usage, temperature).
 * Both serialize to JSON wire format.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "Stats.h"
#include "../../Channels.h"
#include "NLog.h"

namespace nsdk::transport_nimbus
{
    static constexpr const char* TAG_STAT_FULL         = "Full";
    static constexpr const char* TAG_STAT_CLIENT       = "Client";
    static constexpr const char* TAG_STAT_SERVER       = "Server";
    static constexpr const char* TAG_STAT_ENCODER      = "Encoder";
    static constexpr const char* TAG_STAT_DECODER      = "Decoder";
    static constexpr const char* TAG_STAT_DECODER_QUEUE = "DecQueue";
    static constexpr const char* TAG_STAT_NETWORK      = "Network";
    static constexpr const char* TAG_STAT_ENCRYPT      = "Encr";
    static constexpr const char* TAG_STAT_DECRYPT      = "Decr";
    static constexpr const char* TAG_STAT_AVDESYNC     = "AVDesync";
    static constexpr const char* TAG_STAT_FPS_RX       = "FpsR";
    static constexpr const char* TAG_STAT_GPU_CLOCK    = "GpuClock";
    static constexpr const char* TAG_STAT_GPU_USAGE    = "GpuUsage";
    static constexpr const char* TAG_STAT_GPU_TEMP     = "GpuTemp";
    static constexpr const char* TAG_STAT_CPU_CLOCK    = "CpuCLock";
    static constexpr const char* TAG_STAT_CPU_TEMP     = "CpuTemp";
    static constexpr const char* TAG_STREAM_ID         = "StreamID";

    // ─────────────────────────────────────────────────────────────────────────
    // Statistics — client latency report
    // ─────────────────────────────────────────────────────────────────────────

    Statistics::Statistics()
        : Message(static_cast<uint8_t>(SERVICE_OP_CODE::STAT_LATENCY))
    {
    }

    Statistics::Statistics(
        transport_common::StreamID streamID,
        float full, float client, float server, float encoder,
        float network, float decoder, float encryption, float decryption,
        int32_t decoderQueue, float avDesync, float fpsRx)
        : Message(static_cast<uint8_t>(SERVICE_OP_CODE::STAT_LATENCY))
        , m_Full(full), m_Client(client), m_Server(server)
        , m_Encoder(encoder), m_Network(network), m_Decoder(decoder)
        , m_EncrLatency(encryption), m_DecrLatency(decryption)
        , m_DecoderQueue(decoderQueue), m_AVDesync(avDesync)
        , m_FpsRx(fpsRx), m_StreamID(streamID)
    {
        nlohmann::json root = nlohmann::json::object();

        if (m_Full != 0)
            root[TAG_STAT_FULL] = m_Full;
        if (m_Client != 0)
            root[TAG_STAT_CLIENT] = m_Client;
        if (m_Server != 0)
            root[TAG_STAT_SERVER] = m_Server;
        if (m_Encoder != 0)
            root[TAG_STAT_ENCODER] = m_Encoder;
        if (m_Decoder != 0)
            root[TAG_STAT_DECODER] = m_Decoder;
        if (m_Network != 0)
            root[TAG_STAT_NETWORK] = m_Network;
        if (m_DecoderQueue != 0)
            root[TAG_STAT_DECODER_QUEUE] = m_DecoderQueue;
        if (m_EncrLatency != 0)
            root[TAG_STAT_ENCRYPT] = m_EncrLatency;
        if (m_DecrLatency != 0)
            root[TAG_STAT_DECRYPT] = m_DecrLatency;
        if (m_AVDesync != 0)
            root[TAG_STAT_AVDESYNC] = m_AVDesync;
        if (m_FpsRx != 0)
            root[TAG_STAT_FPS_RX] = m_FpsRx;
        if (m_StreamID != transport_common::DEFAULT_STREAM)
            root[TAG_STREAM_ID] = m_StreamID;

        m_Data += root.dump();
    }

    bool Statistics::FromJSON(const nlohmann::json& root)
    {
        if (root.contains(TAG_STAT_FULL) && root[TAG_STAT_FULL].is_number())
            m_Full = root[TAG_STAT_FULL].get<float>();
        if (root.contains(TAG_STAT_CLIENT) && root[TAG_STAT_CLIENT].is_number())
            m_Client = root[TAG_STAT_CLIENT].get<float>();
        if (root.contains(TAG_STAT_SERVER) && root[TAG_STAT_SERVER].is_number())
            m_Server = root[TAG_STAT_SERVER].get<float>();
        if (root.contains(TAG_STAT_ENCODER) && root[TAG_STAT_ENCODER].is_number())
            m_Encoder = root[TAG_STAT_ENCODER].get<float>();
        if (root.contains(TAG_STAT_DECODER) && root[TAG_STAT_DECODER].is_number())
            m_Decoder = root[TAG_STAT_DECODER].get<float>();
        if (root.contains(TAG_STAT_NETWORK) && root[TAG_STAT_NETWORK].is_number())
            m_Network = root[TAG_STAT_NETWORK].get<float>();
        if (root.contains(TAG_STAT_DECODER_QUEUE) && root[TAG_STAT_DECODER_QUEUE].is_number_integer())
            m_DecoderQueue = root[TAG_STAT_DECODER_QUEUE].get<int32_t>();
        if (root.contains(TAG_STAT_ENCRYPT) && root[TAG_STAT_ENCRYPT].is_number())
            m_EncrLatency = root[TAG_STAT_ENCRYPT].get<float>();
        if (root.contains(TAG_STAT_DECRYPT) && root[TAG_STAT_DECRYPT].is_number())
            m_DecrLatency = root[TAG_STAT_DECRYPT].get<float>();
        if (root.contains(TAG_STAT_AVDESYNC) && root[TAG_STAT_AVDESYNC].is_number())
            m_AVDesync = root[TAG_STAT_AVDESYNC].get<float>();
        if (root.contains(TAG_STAT_FPS_RX) && root[TAG_STAT_FPS_RX].is_number())
            m_FpsRx = root[TAG_STAT_FPS_RX].get<float>();
        if (root.contains(TAG_STREAM_ID) && root[TAG_STREAM_ID].is_number_integer())
            m_StreamID = root[TAG_STREAM_ID].get<int64_t>();
        else
            m_StreamID = transport_common::DEFAULT_STREAM;

        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // ServerStat — server GPU/CPU stats
    // ─────────────────────────────────────────────────────────────────────────

    ServerStat::ServerStat()
        : Message(static_cast<uint8_t>(SERVICE_OP_CODE::SERVER_STAT))
    {
    }

    ServerStat::ServerStat(
        transport_common::StreamID streamID,
        int32_t gpuClk, int32_t gpuUsage, int32_t gpuTemp,
        int32_t cpuClk, int32_t cpuTemp)
        : Message(static_cast<uint8_t>(SERVICE_OP_CODE::SERVER_STAT))
        , m_gpuClk(gpuClk), m_gpuUsage(gpuUsage), m_gpuTemp(gpuTemp)
        , m_cpuClk(cpuClk), m_cpuTemp(cpuTemp), m_StreamID(streamID)
    {
        nlohmann::json root = nlohmann::json::object();

        if (m_gpuClk != 0)
            root[TAG_STAT_GPU_CLOCK] = m_gpuClk;
        if (m_gpuUsage != 0)
            root[TAG_STAT_GPU_USAGE] = m_gpuUsage;
        if (m_gpuTemp != 0)
            root[TAG_STAT_GPU_TEMP] = m_gpuTemp;
        if (m_cpuClk != 0)
            root[TAG_STAT_CPU_CLOCK] = m_cpuClk;
        if (m_cpuTemp != 0)
            root[TAG_STAT_CPU_TEMP] = m_cpuTemp;
        if (streamID != transport_common::DEFAULT_STREAM)
            root[TAG_STREAM_ID] = m_StreamID;

        m_Data += root.dump();
    }

    bool ServerStat::FromJSON(const nlohmann::json& root)
    {
        if (root.contains(TAG_STAT_GPU_CLOCK) && root[TAG_STAT_GPU_CLOCK].is_number_integer())
            m_gpuClk = root[TAG_STAT_GPU_CLOCK].get<int32_t>();
        if (root.contains(TAG_STAT_GPU_USAGE) && root[TAG_STAT_GPU_USAGE].is_number_integer())
            m_gpuUsage = root[TAG_STAT_GPU_USAGE].get<int32_t>();
        if (root.contains(TAG_STAT_GPU_TEMP) && root[TAG_STAT_GPU_TEMP].is_number_integer())
            m_gpuTemp = root[TAG_STAT_GPU_TEMP].get<int32_t>();
        if (root.contains(TAG_STAT_CPU_CLOCK) && root[TAG_STAT_CPU_CLOCK].is_number_integer())
            m_cpuClk = root[TAG_STAT_CPU_CLOCK].get<int32_t>();
        if (root.contains(TAG_STAT_CPU_TEMP) && root[TAG_STAT_CPU_TEMP].is_number_integer())
            m_cpuTemp = root[TAG_STAT_CPU_TEMP].get<int32_t>();
        if (root.contains(TAG_STREAM_ID) && root[TAG_STREAM_ID].is_number_integer())
            m_StreamID = root[TAG_STREAM_ID].get<int64_t>();
        else
            m_StreamID = transport_common::DEFAULT_STREAM;

        return true;
    }

} // namespace nsdk::transport_nimbus

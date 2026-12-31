/*
 * NimbusStream SDK — Subscriber Implementation
 * File #029 — Section 2: transport-nimbus
 * AMD ref: transport-amd/Subscriber.cpp (420 lines)
 * Namespace: nsdk::transport_nimbus
 *
 * Per-client subscriber state: message transmission with optional encryption,
 * per-channel bandwidth/latency statistics, device event handling,
 * remote timestamp tracking for turnaround latency measurement.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
#endif

#include "Subscriber.h"
#include "TransportServerImpl.h"
#include "Channels.h"
#include "messages/audio/AudioInit.h"
#include "messages/audio/AudioData.h"
#include "messages/sensors/DeviceEvent.h"
#include "messages/service/Stats.h"
#include "../../util/encryption/NCipher.h"
#include "NLog.h"

#include <sstream>
#include <iomanip>
#include <cstring>
#include <chrono>

namespace
{
    static constexpr const char* LOG_TAG = "Subscriber";
    static constexpr nsdk::npts NSDK_SECOND = 10000000LL;
    static constexpr float STATS_UPDATE_PERIOD = float(NSDK_SECOND * 3);

    inline nsdk::npts HighPrecisionClock()
    {
        auto now = std::chrono::high_resolution_clock::now();
        auto ns  = std::chrono::duration_cast<std::chrono::nanoseconds>(
                       now.time_since_epoch()).count();
        return static_cast<nsdk::npts>(ns / 100);
    }
}

#define NSDK_RETURN_IF_FALSE(expr, retval, ...) \
    do { if (!(expr)) { NLog::Error(LOG_TAG, __VA_ARGS__); return retval; } } while(0)

namespace nsdk::transport_nimbus
{
    // Bring NBufferPtr into scope
    using nsdk::transport_common::NBufferPtr;
    using nsdk::transport_common::NBuffer;

    // ─────────────────────────────────────────────────────────────────────────
    // NHighPrecisionClock — declared in Subscriber.h, used by ServerSessionImpl
    // Returns current time in 100-nanosecond units (matches AMD's amf_high_precision_clock)
    // ─────────────────────────────────────────────────────────────────────────

    npts NHighPrecisionClock()
    {
        auto now = std::chrono::high_resolution_clock::now();
        auto ns  = std::chrono::duration_cast<std::chrono::nanoseconds>(
                       now.time_since_epoch()).count();
        return static_cast<npts>(ns / 100);
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Construction / Destruction
    // ─────────────────────────────────────────────────────────────────────────

    Subscriber::Subscriber(Session::Ptr pClientSession)
        : m_pClientSession(pClientSession)
    {
        m_StatTime = HighPrecisionClock();
    }

    Subscriber::~Subscriber()
    {
        m_pCipher = nullptr;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Getters / Setters
    // ─────────────────────────────────────────────────────────────────────────

    const char* Subscriber::GetID() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_ID.empty() ? nullptr : m_ID.c_str();
    }

    const char* Subscriber::GetSessionID() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_SessionID.empty() ? nullptr : m_SessionID.c_str();
    }

    const char* Subscriber::GetSubscriberIPAddress() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_pClientSession->GetPeerUrl();
    }

    const char* Subscriber::GetSubscriberPlatform() const
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        return m_UserPlatform.empty() ? nullptr : m_UserPlatform.c_str();
    }

    void Subscriber::SetID(const char* pID)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        if (pID != nullptr)
        {
            m_ID = pID;
        }
    }

    transport_common::Result Subscriber::SetSessionID(const char* sessionID)
    {
        NSDK_RETURN_IF_FALSE(sessionID != nullptr,
            transport_common::Result::INVALID_ARG,
            "sessionID cannot be NULL");

        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_SessionID = sessionID;
        return transport_common::Result::OK;
    }

    transport_common::Result Subscriber::SetSubscriberPlatformInfo(
        const char* platform)
    {
        NSDK_RETURN_IF_FALSE(platform != nullptr,
            transport_common::Result::INVALID_ARG,
            "platform cannot be NULL");

        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_UserPlatform = platform;
        return transport_common::Result::OK;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Message Transmission (with optional encryption)
    // ─────────────────────────────────────────────────────────────────────────

    transport_common::Result Subscriber::TransmitMessage(
        const void* msg, size_t msgLength)
    {
        return TransmitMessage(Channel::USER_DEFINED, msg, msgLength);
    }

    transport_common::Result Subscriber::TransmitMessage(
        Channel channel, const void* msg, size_t msgLen)
    {
        uint8_t* msgToSend = static_cast<uint8_t*>(const_cast<void*>(msg));
        size_t bytesToSend = msgLen;
        Session::Ptr pSession;
        std::shared_ptr<NCipher> pCipher;
        uint8_t commandCode = msgToSend[0];

        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            pSession = m_pClientSession;
            if (pSession == nullptr)
            {
                return transport_common::Result::FAIL;
            }
            pCipher = m_pCipher;
        }

        // Encrypt if cipher is available
        std::vector<uint8_t> cipherBuffer;
        if (pCipher != nullptr)
        {
            npts encryptStart = HighPrecisionClock();
            size_t cipherBufSize = pCipher->GetCipherTextBufferSize(msgLen);
            NSDK_RETURN_IF_FALSE(cipherBufSize != 0,
                transport_common::Result::FAIL,
                "Zero-length cipher buffer");

            cipherBuffer.resize(cipherBufSize);
            size_t cipherTextSize = 0;
            bool ok = pCipher->Encrypt(msg, msgLen,
                                       cipherBuffer.data(), &cipherTextSize);
            NSDK_RETURN_IF_FALSE(ok, transport_common::Result::INVALID_ARG,
                "Encrypt failed");

            msgToSend = cipherBuffer.data();
            bytesToSend = cipherBufSize;
            m_EncryptTimeAccum += HighPrecisionClock() - encryptStart;
        }

        npts sendStart = HighPrecisionClock();
        transport_common::Result resOut =
            pSession->Send(channel, msgToSend, bytesToSend);
        npts sendDuration = HighPrecisionClock() - sendStart;

        // ── Statistics accumulation ──
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);

            m_TotalBytesTx += bytesToSend;
            m_TotalTxTimeAccum += sendDuration;
            ++m_TotalTxCnt;

            switch (channel)
            {
            case Channel::VIDEO_OUT:
                m_VideoBytesTx += bytesToSend;
                m_VideoTxTimeAccum += sendDuration;
                if (static_cast<VIDEO_OP_CODE>(commandCode) == VIDEO_OP_CODE::DATA)
                    ++m_VideoTxCnt;
                break;
            case Channel::AUDIO_OUT:
                m_AudioBytesTx += bytesToSend;
                m_AudioTxTimeAccum += sendDuration;
                if (static_cast<AUDIO_OP_CODE>(commandCode) == AUDIO_OP_CODE::DATA)
                    ++m_AudioTxCnt;
                break;
            case Channel::SENSORS_OUT:
                m_CtrlBytesTx += bytesToSend;
                m_CtrlTxTimeAccum += sendDuration;
                ++m_CtrlTxCnt;
                break;
            case Channel::USER_DEFINED:
                m_UserBytesTx += bytesToSend;
                m_UserTxTimeAccum += sendDuration;
                ++m_UserTxCnt;
                break;
            default:
                break;
            }

            if (m_WorstSendTime < sendDuration)
                m_WorstSendTime = sendDuration;

            if (sendDuration > NSDK_SECOND / 10) // > 100ms
            {
                m_SlowSendCnt++;
                NLog::Warning(LOG_TAG,
                    "Send() took %.2f ms msgLen=%d",
                    sendDuration / 10000.0, static_cast<int>(msgLen));
            }

            UpdateLocalStats();
        }

        return resOut;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Device Event Handling
    // ─────────────────────────────────────────────────────────────────────────

    transport_common::Result Subscriber::OnEvent(
        DeviceEvent& data, size_t dataSize)
    {
        m_CtrlBytesRx += dataSize;
        ++m_CtrlRxCnt;
        AddRemoteTimestamp(data);
        return transport_common::Result::OK;
    }

    void Subscriber::AddRemoteTimestamp(const DeviceEvent& event)
    {
        const DeviceEvent::DataCollection& coll = event.GetDataCollection();
        npts now = HighPrecisionClock();

        for (auto it = coll.begin(); it != coll.end(); ++it)
        {
            const std::string& id = it->first;
            if (id.find("_pose") != std::string::npos)
            {
                for (auto it_pose = it->second.begin();
                     it_pose != it->second.end(); ++it_pose)
                {
                    npts headPoseTimestamp;
                    if (it_pose->GetTimestampValue(headPoseTimestamp))
                    {
                        AddRemoteTimestamp(now, headPoseTimestamp);
                    }
                }
            }
        }
    }

    void Subscriber::AddRemoteTimestamp(npts local, npts remote)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_LocalToRemoteTimeMap.push_back(
            LocalToRemoteTimeMapping(local, remote));
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Statistics
    // ─────────────────────────────────────────────────────────────────────────

    void Subscriber::UpdateLocalStats()
    {
        npts now = HighPrecisionClock();
        npts elapsed = now - m_StatTime;

        if (elapsed > static_cast<npts>(STATS_UPDATE_PERIOD))
        {
            float elapsedSec = static_cast<float>(elapsed) / 10000000.0f;
            int eyeCount = m_EncoderStereo ? 2 : 1;

            float rxBandwidth = static_cast<float>(
                (m_AudioBytesRx + m_CtrlBytesRx + m_UserBytesRx) * 8)
                / elapsedSec;
            float txBandwidth = static_cast<float>(m_TotalBytesTx * 8)
                / elapsedSec;

            m_Stats["BandwidthTotalIn"]  = rxBandwidth;
            m_Stats["BandwidthTotalOut"] = txBandwidth;
            m_Stats["BandwidthEstimate"] = txBandwidth + rxBandwidth;

            if (m_TotalTxCnt > 0)
                m_Stats["TotalSendTime"] =
                    static_cast<float>(m_TotalTxTimeAccum)
                    / static_cast<float>(m_TotalTxCnt) / 10000.0f;

            m_Stats["BandwidthVideoOut"] =
                static_cast<float>(m_VideoBytesTx * 8) / elapsedSec;
            if (m_VideoTxCnt > 0)
                m_Stats["VideoSendTime"] =
                    static_cast<float>(m_VideoTxTimeAccum)
                    / static_cast<float>(m_VideoTxCnt)
                    / static_cast<float>(NSDK_SECOND);

            m_Stats["BandwidthAudioIn"] =
                static_cast<float>(m_AudioBytesRx * 8) / elapsedSec;
            m_Stats["BandwidthAudioOut"] =
                static_cast<float>(m_AudioBytesTx * 8) / elapsedSec;

            m_Stats["BandwidthCtrlIn"] =
                static_cast<float>(m_CtrlBytesRx * 8) / elapsedSec;
            m_Stats["BandwidthCtrlOut"] =
                static_cast<float>(m_CtrlBytesTx * 8) / elapsedSec;

            m_Stats["VideoFpsAtTx"] =
                static_cast<float>(m_VideoTxCnt) / elapsedSec / eyeCount;

            m_Stats["SlowSendCount"] = static_cast<float>(m_SlowSendCnt);
            m_Stats["WorstSendTime"] =
                static_cast<float>(m_WorstSendTime) / 10000.0f;

            // Reset accumulators
            m_TotalBytesTx = m_VideoBytesTx = m_AudioBytesTx = 0;
            m_CtrlBytesTx = m_UserBytesTx = 0;
            m_TotalTxTimeAccum = m_VideoTxTimeAccum = 0;
            m_AudioTxTimeAccum = m_CtrlTxTimeAccum = 0;
            m_UserTxTimeAccum = m_EncryptTimeAccum = m_DecryptTimeAccum = 0;
            m_TotalTxCnt = m_VideoTxCnt = m_AudioTxCnt = 0;
            m_CtrlTxCnt = m_UserTxCnt = m_TotalRxCnt = 0;
            m_AudioBytesRx = m_CtrlBytesRx = m_UserBytesRx = 0;
            m_AudioRxCnt = m_CtrlRxCnt = m_UserRxCnt = 0;
            m_SlowSendCnt = 0;
            m_WorstSendTime = 0;
            m_StatTime = now;
        }
    }

    void Subscriber::UpdateStatsFromClient(const Statistics& stat)
    {
        m_Stats["FullLatency"]     = stat.GetFull();
        m_Stats["ServerLatency"]   = stat.GetServer();
        m_Stats["EncoderLatency"]  = stat.GetEncoder();
        m_Stats["ClientLatency"]   = stat.GetClient();
        m_Stats["NetworkLatency"]  = stat.GetNetwork();
        m_Stats["DecoderLatency"]  = stat.GetDecoder();
        m_Stats["DecoderQueueDepth"] =
            static_cast<float>(stat.GetDecoderQueueDepth());
        m_Stats["ClientEncryptLatency"] = stat.GetEncryptionLatency();
        m_Stats["ClientDecryptLatency"] = stat.GetDecryptionLatency();
        m_Stats["AVDesync"]        = stat.GetAVDesync();
        m_Stats["VideoFpsAtRx"]    = stat.GetFpsRx();
        m_Stats["ForceIDRReqCount"] =
            static_cast<float>(m_ForceIDRReqCnt);
        m_ForceIDRReqCnt = 0;
        m_Stats["UpdateTime"] =
            static_cast<float>(HighPrecisionClock());
    }

    transport_common::Result Subscriber::GetSessionStatistics(
        StatsPropertyMap* pStatistics)
    {
        if (pStatistics == nullptr)
            return transport_common::Result::INVALID_ARG;

        *pStatistics = m_Stats;
        return transport_common::Result::OK;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Cipher management
    // ─────────────────────────────────────────────────────────────────────────

    void Subscriber::SetCipher(std::shared_ptr<NCipher> pCipher)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_pCipher = pCipher;
    }

    transport_common::Result Subscriber::GetCipher(
        std::shared_ptr<NCipher>* pCipher) const
    {
        NSDK_RETURN_IF_FALSE(pCipher != nullptr,
            transport_common::Result::FAIL, "pCipher cannot be NULL");
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        *pCipher = m_pCipher;
        return transport_common::Result::OK;
    }

    void Subscriber::AddDecryptionTime(npts decryptTime)
    {
        std::lock_guard<std::recursive_mutex> lock(m_Guard);
        m_DecryptTimeAccum += decryptTime;
        ++m_TotalRxCnt;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Audio IN message handling (client → server microphone)
    // ─────────────────────────────────────────────────────────────────────────

    void Subscriber::OnAudioInMessage(
        uint8_t opcode, const void* msg, size_t len,
        transport_common::SessionHandle session,
        transport_common::ServerTransport::AudioReceiverCallback* pARCallback)
    {
        size_t messageLen = std::strlen(
            static_cast<const char*>(msg) + 1) + 1;
        const void* audioDataPtr =
            static_cast<const uint8_t*>(msg) + messageLen + 1;
        size_t audioDataSize = len - messageLen - 1;

        switch (static_cast<AUDIO_OP_CODE>(opcode))
        {
        case AUDIO_OP_CODE::INIT:
        {
            AudioInit audioInit;
            if (!audioInit.ParseBuffer(msg, len))
            {
                NLog::Error(LOG_TAG,
                    "OnAudioInMessage: INIT - invalid JSON");
            }
            else if (pARCallback != nullptr)
            {
                pARCallback->OnAudioInit(
                    session, audioInit.GetStreamID(),
                    audioInit.GetCodecID().c_str(), audioInit.GetID(),
                    audioInit.GetChannels(), audioInit.GetChannelLayout(),
                    audioInit.GetSampleRate(),
                    audioDataPtr, audioDataSize);
            }
            break;
        }
        case AUDIO_OP_CODE::DATA:
        {
            AudioData audioData;
            if (!audioData.ParseBuffer(msg, len))
            {
                NLog::Error(LOG_TAG,
                    "OnAudioInMessage: DATA - invalid JSON");
            }
            else if (pARCallback != nullptr)
            {
                size_t sizeToDecode = audioData.IsSizePresent()
                    ? static_cast<size_t>(audioData.GetSize())
                    : audioDataSize;

                NBufferPtr pBuffer = std::make_shared<NBuffer>(sizeToDecode);
                std::memcpy(pBuffer->GetNative(), audioDataPtr, sizeToDecode);
                pBuffer->SetPts(audioData.GetPts());

                transport_common::ReceivableAudioBuffer buffer(
                    pBuffer, audioData.GetSequenceNumber(),
                    audioData.GetDiscontinuity());
                pARCallback->OnAudioBuffer(
                    session, audioData.GetStreamID(), buffer);
            }
            break;
        }
        default:
            NLog::Error(LOG_TAG,
                "OnAudioInMessage - invalid opcode %d", opcode);
            break;
        }

        // Statistics
        m_AudioBytesRx += len;
        ++m_AudioRxCnt;
    }

    void Subscriber::OnUserDefinedMessage(
        const void* /*message*/, size_t messageSize)
    {
        m_UserBytesRx += messageSize;
        ++m_UserRxCnt;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Send controller event to client
    // ─────────────────────────────────────────────────────────────────────────

    transport_common::Result Subscriber::SendEvent(
        const char* id, const NCtlEvent* pEvent)
    {
        transport_common::Result result = transport_common::Result::FAIL;
        Session::Ptr session;
        {
            std::lock_guard<std::recursive_mutex> lock(m_Guard);
            session = m_pClientSession;
        }

        if (session != nullptr)
        {
            DeviceEvent data;
            data.AddValue(id, pEvent->value, pEvent->flags);
            data.Prepare();
            result = TransmitMessage(Channel::SENSORS_OUT,
                                     data.GetSendData(), data.GetSendSize());
        }
        return result;
    }

} // namespace nsdk::transport_nimbus

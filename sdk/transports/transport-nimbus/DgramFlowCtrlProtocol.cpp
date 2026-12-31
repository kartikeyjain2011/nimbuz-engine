/*
 * NimbusStream SDK — Datagram Flow Control Protocol Implementation
 *
 * AMD reference: sdk/transports/transport-amd/DgramFlowCtrlProtocol.cpp (1199 lines)
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * Implements UDP datagram fragmentation/reassembly protocol:
 *   - FlowCtrlProtocol: fragment, reassemble, retransmit
 *   - Fragment: single datagram fragment with header
 *   - Buffer: reassembly buffer for incoming fragments
 *   - MessageChunks: missing chunk tracking for retransmission
 *   - MessageMonitor: adaptive fragment sizing based on loss
 *
 * AMD -> NimbusStream:
 *   std::recursive_mutex -> std::recursive_mutex
 *   amf::AMFLock -> std::lock_guard<std::recursive_mutex>
 *   npts -> npts
 *   int64_t -> int64_t
 *   NHighPrecisionClock() -> nimbus_high_precision_clock()
 *   AMFTraceError/Info/Debug -> NLog::Error/Info/Debug
 *   NSDK_SECOND -> NIMBUS_SECOND
 *   net::Socket::Result -> NSocketResult
 *
 * MIT License - Copyright (c) 2025 NimbusPlay
 */

#include "FlowCtrlProtocol.h"
#include "NLog.h"

#include <time.h>
#include <queue>
#include <sstream>
#include <cstring>

//#define PRINT_EXTRA_LOGS
namespace nsdk::transport_nimbus
{
    static constexpr const char* LOG_TAG = "DgramFlowCtrlProtocol";

    // High-precision clock in 100-nanosecond units (matches AMD's amf_high_precision_clock)
    static inline npts nimbus_high_precision_clock()
    {
        auto now = std::chrono::high_resolution_clock::now();
        auto duration = now.time_since_epoch();
        return std::chrono::duration_cast<std::chrono::duration<npts, std::ratio<1, 10000000>>>(duration).count();
    }

    static constexpr npts NIMBUS_SECOND = 10000000; // 1 second in 100ns units


    //--------------------------------------------------------------------------------------------------------------------
    // FlowCtrlProtocol
    //--------------------------------------------------------------------------------------------------------------------

    FlowCtrlProtocol::FlowCtrlProtocol(uint32_t version)
    {
        for (int ch = 0; ch < static_cast<int>(Channel::CHANNELS_COUNT); ++ch)
        {
            m_CurMessageID[ch] = 1;
            m_LastMessageID[ch] = 0;
        }
        Init(version);
    }

    FlowCtrlProtocol::~FlowCtrlProtocol() noexcept
    {
        NLog::Debug(LOG_TAG, "~FlowCtrlProtocol()");
    }

    //--------------------------------------------------------------------------------------------------------------------
    void FlowCtrlProtocol::UpgradeProtocol(uint32_t upgradeVersion)
    {
        NLog::Debug(LOG_TAG, "UpgradeProtocol(%d)", upgradeVersion);
        if (upgradeVersion != m_version)
        {
            Init(upgradeVersion, m_bEnableProfile);

            // Sender increments message ids after sending.
            // Need to keep track on that logic when upgrade. Increment not used channels ids.
            for (MessageID& curMsgId : m_CurMessageID)
            {
                if (curMsgId == 0)
                {
                    ++curMsgId;
                }
            }

            // Empty missing messages set
            for (MessageMarksMap& msgMap : m_RequestedMissingID)
            {
                msgMap.clear();
            }
        }
    }

    //--------------------------------------------------------------------------------------------------------------------
    void FlowCtrlProtocol::Init(uint32_t version, bool bEnableProfile)
    {
        m_version = version;
        m_bEnableProfile = bEnableProfile;
        m_bFirstMessage = true;
        m_lastMsgRecievedClock = 0;
        m_MaxFragmentSize = MAX_DATAGRAM_SIZE;
        m_maxChannelID = static_cast<uint8_t>(Channel::CHANNELS_COUNT) - 1;

        for (MessageMap& msg : m_IncomingMessages)
        {
            msg.clear();
        }
    }

    //--------------------------------------------------------------------------------------------------------------------
    uint32_t FlowCtrlProtocol::MaxSupportedVersion(uint32_t minLocal, uint32_t maxLocal, uint32_t minRemote, uint32_t maxRemote) const noexcept
    {
        if (minLocal > maxRemote || maxLocal < minRemote)
        {
            return PROTOCOL_VERSION_UNSUPPORTED;
        }
        return (maxLocal > maxRemote) ? maxRemote : maxLocal;
    }

    //--------------------------------------------------------------------------------------------------------------------
    void FlowCtrlProtocol::PurgeStaleBuffers(uint8_t channelID)
    {
        std::lock_guard<std::recursive_mutex> lock(m_incomingCs);

        for (MessageMap::iterator it = m_IncomingMessages[channelID].begin(); it != m_IncomingMessages[channelID].end();)
        {
            int distID = CalcDistance(m_LastMessageID[channelID], it->first);

            if (distID < 0)
            {
                it = m_IncomingMessages[channelID].erase(it);
            }
            else
            {
                it++;
            }
        }
    }

    //--------------------------------------------------------------------------------------------------------------------
    bool FlowCtrlProtocol::PromoteMessage(ProcessIncomingCallback& callback, uint8_t channelID)
    {
        bool sent = false;
        Buffer::Ptr fragmentBuffer = nullptr;
        {
            std::lock_guard<std::recursive_mutex> lock(m_incomingCs);
            FlowCtrlProtocol::MessageID currentID = m_LastMessageID[channelID];

            currentID++;
            for (MessageMap::iterator it = m_IncomingMessages[channelID].begin(); it != m_IncomingMessages[channelID].end();)
            {
                if (it->second->GetBytesRemaining() == 0 && (currentID == it->first || GetEnableProfile()))
                {
                    m_LastMessageID[channelID] = it->first;
                    fragmentBuffer = it->second;
                    it = m_IncomingMessages[channelID].erase(it);

                    if (fragmentBuffer != nullptr)
                    {
                        callback.OnCompleteMessage(m_LastMessageID[channelID], fragmentBuffer->GetData(), fragmentBuffer->GetSize(), fragmentBuffer->GetPeerAddress(), fragmentBuffer->GetChannelID());
                        m_lastMsgRecievedClock = nimbus_high_precision_clock();
                        currentID++;
                        sent = true;
                    }
                }
                else if (sent)
                {
                    break;
                }
                else
                {
                    it++;
                }
            }
        }

        return sent;
    }

    //--------------------------------------------------------------------------------------------------------------------
    FlowCtrlProtocol::Result FlowCtrlProtocol::ProcessFragment(const void* buf, uint32_t bufSize, const NSocketAddress& receivedFrom,
        ProcessIncomingCallback& incomingCallback, ProcessOutgoingCallback* outgoingCallback)
    {
        FlowCtrlProtocol::Result result = FlowCtrlProtocol::Result::OK;
        Fragment fragment;
        if (fragment.ParseFromBuffer(buf, bufSize) != FlowCtrlProtocol::Result::OK)
        {
            result = FlowCtrlProtocol::Result::INCOMPLETE_FRAGMENT;
        }
        else
        {
            bool bMessageComplete = false;
            uint8_t channelID = fragment.GetChannelID();
            {
                std::lock_guard<std::recursive_mutex> lock(m_incomingCs);

                // The case when sender handles missing fragment requested from receiver
                if (channelID == static_cast<uint8_t>(Channel::SYSTEM))
                {
                    return ProcessMissingFragmentsRequest(fragment, outgoingCallback);
                }

                MessageID messageID = fragment.GetMessageID();
                uint32_t messageSize = fragment.GetMessageSize();
                if (m_bFirstMessage)
                {
                    m_LastMessageID[channelID] = messageID - 1;
                    m_bFirstMessage = false;
                }

                int distance = CalcDistance(m_LastMessageID[channelID], messageID);
#ifdef NSDK_FLOW_CTRL_DEBUG
                // Debug-only: per-fragment logging. Disabled in release builds
                // because this fires on every UDP fragment (thousands/sec at 60fps).
                // Per AMD Streaming SDK: flow control hot path must be zero-overhead.
                fprintf(stderr, "[FlowCtrl] ProcessFragment: ch=%d msgID=%d lastID=%d dist=%d size=%d\n",
                    channelID, (int)(uint32_t)messageID, (int)(uint32_t)m_LastMessageID[channelID], distance, (int)messageSize);
                fflush(stderr);
#endif
                if (distance > 0 || GetEnableProfile())
                {
                    MessageMap::iterator msgIt = m_IncomingMessages[channelID].find(messageID);
                    if (msgIt == m_IncomingMessages[channelID].end())
                    {
                        msgIt = m_IncomingMessages[channelID].insert(std::pair<MessageID, Buffer::Ptr>(messageID,
                            Buffer::Ptr(new Buffer(messageSize, receivedFrom, fragment.GetChannelID())))).first;
                    }
                    else if ((*msgIt).second->GetSize() != messageSize)
                    {
                        (*msgIt).second = Buffer::Ptr(new Buffer(messageSize, receivedFrom, fragment.GetChannelID()));
                    }

                    if (msgIt->second->AddFragment(fragment.GetFragmentOffset(), ((unsigned char*)buf) + sizeof(FragmentHeader), fragment.GetFragmentSize()) == true)
                    {
                        bMessageComplete = true;
                    }

                    // Check for whole missing message(s) and request to resend them again
                    if ((distance > 1 && distance < 0x7FFF) || WaitingForRequestedMessages(channelID))
                    {
                        bMessageComplete = RequestMissingMessages(channelID, messageID, bMessageComplete, incomingCallback);
                    }
                }
                else
                {
                    NLog::Info(LOG_TAG, "Old message received. newID=%d LastMessageID=%d dist=%d size=%d",
                        static_cast<int>(static_cast<uint32_t>(messageID)), static_cast<int>(static_cast<uint32_t>(m_LastMessageID[channelID])), distance, static_cast<int>(messageSize));
                }
            }

            if (bMessageComplete)
            {
                bool bSent = false;
                while (PromoteMessage(incomingCallback, channelID))
                {
                    bSent = true;
                }
                if (bSent == false)
                {
                    TickNotify(incomingCallback, channelID);
                }
            }
        }

        return result;
    }

    //--------------------------------------------------------------------------------------------------------------------
    NSocketResult FlowCtrlProtocol::FragmentMessage(const void* message, uint32_t messageSize,
        uint32_t maxFragmentSize, uint8_t channelID, ProcessOutgoingCallback& onFragmentReadyCB, uint32_t& bytesSent)
    {
        std::lock_guard<std::recursive_mutex> lock(m_outgoingCs);

        NSocketResult res = NSocketResult::OK;
        bytesSent = 0;
        uint32_t bytesRemaining = messageSize;
        m_MaxFragmentSize = maxFragmentSize;

        MessageID messageID = m_CurMessageID[channelID];
        ++m_CurMessageID[channelID];

        // Add to message history for retransmission
        StoreOutgoingMessage(messageID, message, messageSize, channelID);

        while (bytesRemaining > 0)
        {
            uint32_t curFragmentSize = bytesRemaining > maxFragmentSize - sizeof(FragmentHeader) ? maxFragmentSize - sizeof(FragmentHeader) : bytesRemaining;
            Fragment fragment(messageID, message, messageSize, messageSize - bytesRemaining, curFragmentSize, channelID);
            bytesRemaining -= curFragmentSize;

            res = onFragmentReadyCB.OnFragmentReady(fragment, bytesRemaining != 0);
            if (res != NSocketResult::OK)
            {
                NLog::Info(LOG_TAG, "OnFragmentReady() failed with %d", static_cast<int>(res));
                break;
            }
            bytesSent += fragment.GetMessageSize();
        }

        // Monitor sent messages and reduce max fragment size if necessary
        m_MessageMonitor.AddSentMessage(messageSize);
        std::pair<bool, size_t> tpResult = m_MessageMonitor.ProcessWhenTime(maxFragmentSize);
        if (tpResult.first == true)
        {
            onFragmentReadyCB.OnSetMaxFragmentSize(tpResult.second);
            NLog::Info(LOG_TAG, "Max Fragment Size changed: PrevMaxFragmentSize=%d NewMaxFragmentSize=%d",
                static_cast<int>(maxFragmentSize), static_cast<int>(tpResult.second));
        }

        return res;
    }

    //--------------------------------------------------------------------------------------------------------------------
    NSocketResult FlowCtrlProtocol::FragmentStoredMessage(const unsigned char* msgBuf, MessageID messageID, uint32_t messageSize, size_t offset, size_t messageChunkSize,
        uint32_t maxFragmentSize, uint8_t channelID, ProcessOutgoingCallback& onFragmentReadyCB)
    {
        std::lock_guard<std::recursive_mutex> lock(m_outgoingCs);

        NSocketResult res = NSocketResult::OK;
        size_t bytesRemaining = messageChunkSize;
        m_MaxFragmentSize = maxFragmentSize;
        uint32_t fragmentOffset = uint32_t(offset);

        while (bytesRemaining > 0)
        {
            uint32_t curFragmentSize = uint32_t(bytesRemaining > maxFragmentSize - sizeof(FragmentHeader) ? maxFragmentSize - sizeof(FragmentHeader) : bytesRemaining);
            Fragment fragment(messageID, msgBuf, messageSize, fragmentOffset, curFragmentSize, channelID);
            bytesRemaining -= curFragmentSize;
            fragmentOffset += curFragmentSize;

            res = onFragmentReadyCB.OnFragmentReady(fragment, bytesRemaining != 0);

            if (res != NSocketResult::OK)
            {
                NLog::Info(LOG_TAG, "OnFragmentReady() failed with %d", static_cast<int>(res));
                break;
            }
        }
        return res;
    }


    //--------------------------------------------------------------------------------------------------------------------
    bool FlowCtrlProtocol::TickNotify(ProcessIncomingCallback& callback)
    {
        bool bFound = false;
        for (uint8_t i = 0; i <= m_maxChannelID; ++i)
        {
            bFound |= TickNotify(callback, i);
        }
        return bFound;
    }

    bool FlowCtrlProtocol::TickNotify(ProcessIncomingCallback& callback, uint8_t channelID)
    {
        npts now = nimbus_high_precision_clock();
        bool bRet = false;

        {
            std::lock_guard<std::recursive_mutex> lock(m_incomingCs);

            if (m_IncomingMessages[channelID].empty())
            {
                return false;
            }

            npts distanceTime = FlowCtrlProtocol::msgFlushTimeoutInPts;
            int distanceID = 0x10000;
            MessageMap::iterator found = m_IncomingMessages[channelID].end();
            // find ready oldest but stale message
            for (MessageMap::iterator it = m_IncomingMessages[channelID].begin(); it != m_IncomingMessages[channelID].end(); it++)
            {
                if (it->second->GetBytesRemaining() == 0)
                {
                    npts dist = now - it->second->GetLastUpdateTime();
                    int distID = CalcDistance(m_LastMessageID[channelID], it->first);

                    if (distID >= 0 && distID < distanceID)
                    {
                        distanceTime = dist;
                        distanceID = distID;
                        found = it;
                    }
                }
            }

            if (found != m_IncomingMessages[channelID].end() && distanceTime >= FlowCtrlProtocol::msgFlushTimeoutInPts)
            {
                NLog::Info(LOG_TAG, "Message sent from gap (channelID=%d). lastMsgId=%d newID=%d timediff=%5.2fms idDiff=%d queue=%d", channelID,
                    static_cast<int>(static_cast<uint32_t>(m_LastMessageID[channelID])), static_cast<int>(static_cast<uint32_t>(found->first)),
                    distanceTime / 10000.f, distanceID, static_cast<int>(m_IncomingMessages[channelID].size()));
                m_LastMessageID[channelID] = found->first;
                m_LastMessageID[channelID]--;
            }
        }
        bRet = true;
        while (PromoteMessage(callback, channelID))
        {
        }

        PurgeStaleBuffers(channelID);
        return bRet;
    }

    int FlowCtrlProtocol::CalcDistance(FlowCtrlProtocol::MessageID from, FlowCtrlProtocol::MessageID to)
    {
        int dist = static_cast<int>(static_cast<uint32_t>(to)) - static_cast<int>(static_cast<uint32_t>(from));
        if (dist > 0x7FFF)
        {
            dist -= 0x10000;
        }
        else if (dist < -0x7FFF)
        {
            dist += 0x10000;
        }
        return dist;
    }

    void FlowCtrlProtocol::StoreOutgoingMessage(MessageID messageID, const void* message, uint32_t messageSize, uint8_t channelID)
    {
        auto msgIt = m_OutgoingMessages[channelID].find(messageID);
        if (msgIt == m_OutgoingMessages[channelID].end())
        {
            msgIt = m_OutgoingMessages[channelID].insert(std::pair<MessageID, Buffer::Ptr>(messageID,
                Buffer::Ptr(new Buffer(messageSize, NSocketAddress(), static_cast<unsigned char>(channelID))))).first;

            msgIt->second->AddBuffer(0, message, messageSize);

            m_OutgoingMessagesIts[channelID].push_back(msgIt);

            if (m_OutgoingMessagesIts[channelID].size() > sSentMsgHistoryLimit)
            {
                MessageMap::iterator it = m_OutgoingMessagesIts[channelID].front();
                m_OutgoingMessages[channelID].erase(it);
                m_OutgoingMessagesIts[channelID].erase(m_OutgoingMessagesIts[channelID].begin());
            }
        }
    }

    //-------------------------------------------------------------------------------------------------------
    void FlowCtrlProtocol::RequestMissingFragments(MessageChunks& missingChunks, ProcessIncomingCallback& processIncomingCallback)
    {
        MessageChunks::Buf buf = missingChunks.Pack();

        const void* message = static_cast<const void*>(buf.first.get());
        uint32_t messageSize = static_cast<uint32_t>(buf.second);
        uint32_t bytesRemaining = messageSize;
        MessageID messageID = static_cast<MessageID>(nimbus_high_precision_clock() % UINT16_MAX);

        while (bytesRemaining > 0)
        {
            uint32_t curFragmentSize = bytesRemaining > static_cast<uint32_t>(m_MaxFragmentSize) - sizeof(FragmentHeader) ? static_cast<uint32_t>(m_MaxFragmentSize) - sizeof(FragmentHeader) : bytesRemaining;
            Fragment fragment(messageID, message, messageSize, messageSize - bytesRemaining, curFragmentSize, static_cast<unsigned char>(Channel::SYSTEM));
            bytesRemaining -= curFragmentSize;

            NSocketResult res = processIncomingCallback.OnRequestFragment(fragment);

            if (res != NSocketResult::OK)
            {
                NLog::Info(LOG_TAG, "Request Missing Fragments failed with %d", static_cast<int>(res));
                break;
            }
        }
    }

    //-------------------------------------------------------------------------------------------------------
    void FlowCtrlProtocol::RequestMissingChunks(uint8_t channelID, MessageID currMessageID, ProcessIncomingCallback& processIncomingCallback)
    {
        MessageChunks missingChunks;
        for (MessageMap::iterator it = m_IncomingMessages[channelID].begin(); it != m_IncomingMessages[channelID].end(); ++it)
        {
            MessageID messageID = it->first;
            int diff = currMessageID - messageID;
            if (diff <= sSentMsgHistoryLimit && diff > 0 &&
                it->second->GetBytesRemaining() > 0)
            {
                if (m_RequestedMissingID[channelID].find(messageID) == m_RequestedMissingID[channelID].end())
                {
                    Buffer::Ptr fragmentBuffer = it->second;

                    fragmentBuffer->GetMissingChunks(missingChunks.Chunks(channelID, messageID));
                    m_RequestedMissingID[channelID].insert({ messageID, false });

                    NLog::Info(LOG_TAG, "Request Missing Chunks ver %d channelID %d missingMessageID %d RequestedMissingCount %d queue size = %d",
                        m_version, channelID, static_cast<int>(messageID), static_cast<int>(m_RequestedMissingID[channelID].size()), static_cast<int>(m_IncomingMessages[channelID].size()));
                }
            }
        }

        if (missingChunks.HasChunk())
        {
            RequestMissingFragments(missingChunks, processIncomingCallback);
        }
    }

    //-------------------------------------------------------------------------------------------------------
    bool FlowCtrlProtocol::RequestMissingMessages(uint8_t channelID, MessageID currMessageID, bool bMessageComplete, ProcessIncomingCallback& incomingCallback)
    {
        bool bStopWaiting = false;

        MessageMarksMap::iterator itReq = m_RequestedMissingID[channelID].find(currMessageID);
        if (itReq != m_RequestedMissingID[channelID].end())
        {
            itReq->second = true;
            bStopWaiting = !WaitingForRequestedMessages(channelID);
            if (bStopWaiting)
                m_RequestedMissingID[channelID].clear();
            return bStopWaiting;
        }

        MessageID lastMessageID = m_LastMessageID[channelID];
        if (currMessageID - lastMessageID > sSentMsgHistoryLimit)
        {
            bStopWaiting = true;
            m_RequestedMissingID[channelID].clear();
        }
        else
        {
            RequestMissingChunks(channelID, currMessageID, incomingCallback);

            MessageChunks missingChunks;
            for (MessageID missingID = lastMessageID + 1; missingID < currMessageID; ++missingID)
            {
                if (m_RequestedMissingID[channelID].find(missingID) == m_RequestedMissingID[channelID].end() &&
                    m_IncomingMessages[channelID].find(missingID) == m_IncomingMessages[channelID].end())
                {
                    missingChunks.AddChunk(channelID, missingID, 0, 0);
                    m_RequestedMissingID[channelID].insert({ missingID, false });
                }
            }
            if (bMessageComplete)
                m_RequestedMissingID[channelID].insert({ currMessageID, true });

            if (missingChunks.HasChunk())
            {
                RequestMissingFragments(missingChunks, incomingCallback);

                NLog::Info(LOG_TAG, "Request Missing Messages version %d channelID %d RequestedMissingCount %d queue size = %d",
                    m_version, channelID, static_cast<int>(m_RequestedMissingID[channelID].size()), static_cast<int>(m_IncomingMessages[channelID].size()));
            }
        }

        return bStopWaiting;
    }

    //-------------------------------------------------------------------------------------------------------
    bool FlowCtrlProtocol::WaitingForRequestedMessages(uint8_t channelID) const
    {
        bool bWaiting = false;
        const MessageMarksMap& msgMap = m_RequestedMissingID[channelID];
        for (MessageMarksMap::const_iterator it = msgMap.cbegin(); it != msgMap.cend(); ++it)
        {
            if (it->second == false)
            {
                bWaiting = true;
                break;
            }
        }
        return bWaiting;
    }

    //-------------------------------------------------------------------------------------------------------
    FlowCtrlProtocol::Result FlowCtrlProtocol::ProcessMissingFragmentsRequest(const Fragment& fragment, ProcessOutgoingCallback* outgoingCallback)
    {
        FlowCtrlProtocol::Result result = FlowCtrlProtocol::Result::OK;
        if (outgoingCallback != nullptr)
        {
            uint32_t messageSize = fragment.GetMessageSize();
            MessageID messageID = fragment.GetMessageID();
            uint32_t fragmentSize = fragment.GetFragmentSize();
            const void* fragmentData = fragment.GetFragmentData();

            // Free memory if another message received
            if (m_FragmentBuffer.bufSize > 0 && messageID != m_FragmentBuffer.id)
            {
                m_FragmentBuffer.Reset();
            }

            // If whole message received in one fragment
            if (fragmentSize == messageSize)
            {
                NSocketResult res = SendMissingFragments(fragmentData, *outgoingCallback);
                result = (res == NSocketResult::OK) ? FlowCtrlProtocol::Result::OK : FlowCtrlProtocol::Result::FAIL;
            }
            else
            {
                if (nullptr == m_FragmentBuffer.buf)
                {
                    m_FragmentBuffer.bufSize = messageSize;
                    m_FragmentBuffer.buf.reset(new unsigned char[m_FragmentBuffer.bufSize], std::default_delete<unsigned char[]>());
                    m_FragmentBuffer.id = messageID;
                }

                memcpy(&(*m_FragmentBuffer.buf) + fragment.GetFragmentOffset(), fragmentData, fragmentSize);
                m_FragmentBuffer.sizeSoFar += fragmentSize;

                if (m_FragmentBuffer.Complete())
                {
                    NSocketResult res = SendMissingFragments(&(*m_FragmentBuffer.buf), *outgoingCallback);
                    result = (res == NSocketResult::OK) ? FlowCtrlProtocol::Result::OK : FlowCtrlProtocol::Result::FAIL;

                    m_FragmentBuffer.Reset();
                }
            }
        }

        return result;
    }

    //-------------------------------------------------------------------------------------------------------
    NSocketResult FlowCtrlProtocol::SendMissingFragments(const void* chunksData, ProcessOutgoingCallback& onFragmentReadyCB)
    {
        NSocketResult res = NSocketResult::OK;

        std::lock_guard<std::recursive_mutex> lock(m_outgoingCs);

        MessageChunks missingChunks;
        if (missingChunks.Unpack(chunksData))
        {
            for (const auto& chunksMap : missingChunks.messageChunks)
            {
                uint8_t channelID = chunksMap.first;
                for (const auto& messageChunksMap : chunksMap.second)
                {
                    MessageID messageID = messageChunksMap.first;
                    for (const Buffer::BufferChunk& chunk : messageChunksMap.second)
                    {
                        bool bAddLostMsg = true;
                        auto msgIt = m_OutgoingMessages[channelID].find(messageID);
                        if (msgIt != m_OutgoingMessages[channelID].end())
                        {
                            const unsigned char* msgBuf = msgIt->second->GetData();
                            const size_t msgSize = msgIt->second->GetSize();
                            size_t messageChunkSize = (chunk.size > 0) ? chunk.size : msgSize;

                            res = FragmentStoredMessage(msgBuf, messageID, static_cast<uint32_t>(msgSize), chunk.offset, messageChunkSize, static_cast<uint32_t>(m_MaxFragmentSize), static_cast<unsigned char>(channelID), onFragmentReadyCB);

                            if (res == NSocketResult::OK)
                            {
                                NLog::Info(LOG_TAG, "Missing Fragment(s) sent version %d channelID %d messageId=%d missingMessageSize=%d missingFragmentOffset=%zu missingFragmentSize=%zu",
                                    m_version, channelID, static_cast<int>(messageID), static_cast<int>(msgSize), chunk.offset, messageChunkSize);
                            }

                            if (bAddLostMsg)
                            {
                                m_MessageMonitor.AddLostMessage(msgSize, messageID);
                                bAddLostMsg = false;
                            }
                        }
                    }
                }
            }
        }

        return res;
    }

    void FlowCtrlProtocol::ModifyInterval(int64_t value)
    {
        m_MessageMonitor.ModifyInterval(value);
    }

    void FlowCtrlProtocol::ModifyLostMsgCountThreshold(int64_t value)
    {
        m_MessageMonitor.ModifyLostMsgCountThreshold(value);
    }

    void FlowCtrlProtocol::ModifyDecisionThreshold(int64_t value)
    {
        m_MessageMonitor.ModifyDecisionThreshold(value);
    }


    //--------------------------------------------------------------------------------------------------------------------
    // FlowCtrlProtocol::Fragment
    //--------------------------------------------------------------------------------------------------------------------
    FlowCtrlProtocol::Fragment::Fragment()
    {
    }

    FlowCtrlProtocol::Fragment::Fragment(Fragment&& other) noexcept
    {
        operator=(std::move(other));
    }

    FlowCtrlProtocol::Fragment::Fragment(MessageID messageID, const void* messageData, uint32_t messageSize, uint32_t fragmentOffset, uint32_t fragmentSize, uint8_t channelID)
    {
        m_Buf = static_cast<unsigned char*>(malloc(sizeof(FragmentHeader) + fragmentSize));
        if (m_Buf != nullptr)
        {
            reinterpret_cast<FragmentHeader*>(m_Buf)->m_MessageID = htons(messageID);
            reinterpret_cast<FragmentHeader*>(m_Buf)->m_MessageSize = htonl(messageSize);
            reinterpret_cast<FragmentHeader*>(m_Buf)->m_FragmentSize = htonl(fragmentSize);
            reinterpret_cast<FragmentHeader*>(m_Buf)->m_FragmentOffset = htonl(fragmentOffset);
            reinterpret_cast<FragmentHeader*>(m_Buf)->m_ChannelID = channelID;
            memcpy(m_Buf + sizeof(FragmentHeader), reinterpret_cast<const char*>(messageData) + fragmentOffset, fragmentSize);
            m_Allocated = true;
        }
    }

    void FlowCtrlProtocol::Fragment::ReleaseIfNecessary()
    {
        if (m_Buf != nullptr && m_Allocated == true)
        {
            free(m_Buf);
        }
    }

    FlowCtrlProtocol::Fragment::~Fragment() noexcept
    {
        ReleaseIfNecessary();
    }

    FlowCtrlProtocol::Fragment& FlowCtrlProtocol::Fragment::operator=(Fragment&& other) noexcept
    {
        ReleaseIfNecessary();
        m_Buf = std::move(other.m_Buf); other.m_Buf = nullptr;
        m_Allocated = other.m_Allocated; other.m_Allocated = false;
        return *this;
    }

    FlowCtrlProtocol::Result FlowCtrlProtocol::Fragment::ParseFromBuffer(const void* buf, size_t bufSize)
    {
        FlowCtrlProtocol::Result result = Result::OK;
        if (buf == nullptr || bufSize == 0)
        {
            result = Result::INVALID_ARG;
        }
        else if (bufSize <= sizeof(FragmentHeader) || ntohl(reinterpret_cast<const FragmentHeader*>(buf)->m_FragmentSize) + sizeof(FragmentHeader) != bufSize)
        {
            result = Result::INCOMPLETE_FRAGMENT;
        }
        else
        {
            ReleaseIfNecessary();
            m_Buf = const_cast<unsigned char*>(static_cast<const unsigned char*>(buf));
            m_Allocated = false;
        }
        return result;
    }

    //--------------------------------------------------------------------------------------------------------------------
    // FlowCtrlProtocol::Buffer
    //--------------------------------------------------------------------------------------------------------------------
    FlowCtrlProtocol::Buffer::Buffer(size_t size, const NSocketAddress& receivedFrom, uint8_t channelID) :
        m_Size(size),
        m_BytesRemaining(size),
        m_LastUpdated(0),
        m_Buf(nullptr),
        m_ChannelID(channelID)
    {
        m_Buf = static_cast<unsigned char*>(malloc(size));
    }

    FlowCtrlProtocol::Buffer::~Buffer()
    {
        if (m_Buf != nullptr)
        {
            free(m_Buf);
        }
    }

    const NSocketAddress& FlowCtrlProtocol::Buffer::GetPeerAddress() const
    {
        static NSocketAddress s_empty{};
        return s_empty;
    }

    bool FlowCtrlProtocol::Buffer::AddFragment(size_t ofs, const void* const buf, size_t size)
    {
        AddBuffer(ofs, buf, size);
        bool result = (m_BytesRemaining == 0) ? true : false;
        if (m_BytesRemaining == 0)
        {
            ClearBufferChunks();
        }
        else
        {
            UpdateBufferChunks(ofs, size);
        }
        return result;
    }

    void FlowCtrlProtocol::Buffer::AddBuffer(size_t ofs, const void* const buf, size_t size)
    {
        memcpy(m_Buf + ofs, buf, size);
        m_LastUpdated = nimbus_high_precision_clock();
        m_BytesRemaining -= size;
    }

    void FlowCtrlProtocol::Buffer::UpdateBufferChunks(size_t offset, size_t size)
    {
        bool bAdded = false;
        BufferChunk preChunk;
        for (BufferChunks::iterator chIt = m_BufferChunks.begin(); chIt != m_BufferChunks.end(); ++chIt)
        {
            if (preChunk.offset < offset && offset < chIt->offset)
            {
                chIt = m_BufferChunks.insert(chIt, BufferChunk(offset, size));
                bAdded = true;
                break;
            }
            preChunk.offset = chIt->offset;
            preChunk.size = chIt->size;
        }

        if (bAdded == false)
        {
            if (offset == 0)
            {
                m_BufferChunks.push_front(BufferChunk(offset, size));
            }
            else
            {
                m_BufferChunks.push_back(BufferChunk(offset, size));
            }
        }
    }

    bool FlowCtrlProtocol::Buffer::GetMissingChunks(BufferChunks& chunks) const
    {
        chunks.clear();
        BufferChunk prevChunk;
        size_t ofs = 0;
        for (BufferChunks::const_iterator chIt = m_BufferChunks.begin(); chIt != m_BufferChunks.end(); ++chIt)
        {
            ofs = prevChunk.offset + prevChunk.size;
            if (ofs < chIt->offset)
            {
                chunks.push_back(BufferChunk(ofs, chIt->offset - ofs));
            }
            prevChunk.offset = chIt->offset;
            prevChunk.size = chIt->size;
        }

        return !chunks.empty();
    }

    //--------------------------------------------------------------------------------------------------------------------
    // FlowCtrlProtocol::MessageChunks
    //--------------------------------------------------------------------------------------------------------------------
    bool FlowCtrlProtocol::MessageChunks::HasChunk() const
    {
        bool bHasChunk = false;
        if (messageChunks.empty() == false)
        {
            const MessageChunksMap& messageChunksMap = messageChunks.begin()->second;
            if (messageChunksMap.empty() == false)
            {
                const Buffer::BufferChunks& chunks = messageChunksMap.begin()->second;
                bHasChunk = !chunks.empty();
            }
        }
        return bHasChunk;
    }

    FlowCtrlProtocol::MessageChunks::Buf FlowCtrlProtocol::MessageChunks::Pack()
    {
        size_t bufferSize = BufferSize();
        MessageChunks::BufPtr buf(new unsigned char[bufferSize], std::default_delete<unsigned char[]>());
        uint8_t* buffer = buf.get();

        memcpy(buffer, &bufferSize, sizeof(bufferSize));
        buffer += sizeof(bufferSize);

        uint8_t ver = 3;
        memcpy(buffer, &ver, sizeof(ver));
        buffer += sizeof(ver);

        uint8_t trCode = 0;
        memcpy(buffer, &trCode, sizeof(trCode));
        buffer += sizeof(trCode);

        uint8_t channels = static_cast<uint8_t>(messageChunks.size());
        memcpy(buffer, &channels, sizeof(channels));
        buffer += sizeof(channels);

        for (const auto& chunksMap : messageChunks)
        {
            uint8_t channelID = chunksMap.first;
            memcpy(buffer, &channelID, sizeof(channelID));
            buffer += sizeof(channelID);

            uint32_t messages = static_cast<uint32_t>(chunksMap.second.size());
            memcpy(buffer, &messages, sizeof(messages));
            buffer += sizeof(messages);

            for (const auto& messageChunksMap : chunksMap.second)
            {
                MessageID messageID = messageChunksMap.first;
                memcpy(buffer, &messageID, sizeof(messageID));
                buffer += sizeof(messageID);

                uint32_t chunks = static_cast<uint32_t>(messageChunksMap.second.size());
                memcpy(buffer, &chunks, sizeof(chunks));
                buffer += sizeof(chunks);

                for (const Buffer::BufferChunk& chunk : messageChunksMap.second)
                {
                    memcpy(buffer, &chunk, sizeof(chunk));
                    buffer += sizeof(chunk);
                }
            }
        }

        return std::make_pair(buf, bufferSize);
    }

    bool FlowCtrlProtocol::MessageChunks::Unpack(const void* buf)
    {
        if (nullptr == buf)
            return false;

        const unsigned char* buffer = static_cast<const unsigned char*>(buf);

        size_t bufferSize;
        memcpy(&bufferSize, buffer, sizeof(bufferSize));
        buffer += sizeof(bufferSize);

        uint8_t ver;
        memcpy(&ver, buffer, sizeof(uint8_t));
        buffer += sizeof(uint8_t);

        uint8_t trCode;
        memcpy(&trCode, buffer, sizeof(trCode));
        buffer += sizeof(trCode);

        uint8_t channels;
        memcpy(&channels, buffer, sizeof(uint8_t));
        buffer += sizeof(uint8_t);

        for (uint8_t ch = 0; ch < channels; ++ch)
        {
            uint8_t channelID;
            memcpy(&channelID, buffer, sizeof(channelID));
            buffer += sizeof(channelID);
            messageChunks.emplace(std::make_pair(channelID, MessageChunksMap()));

            uint32_t messages;
            memcpy(&messages, buffer, sizeof(messages));
            buffer += sizeof(messages);

            for (uint32_t m = 0; m < messages; ++m)
            {
                MessageID messageID;
                memcpy(&messageID, buffer, sizeof(messageID));
                buffer += sizeof(messageID);
                messageChunks[channelID].emplace(std::make_pair(messageID, Buffer::BufferChunks()));

                uint32_t chunks;
                memcpy(&chunks, buffer, sizeof(chunks));
                buffer += sizeof(chunks);

                for (uint32_t ck = 0; ck < chunks; ++ck)
                {
                    Buffer::BufferChunk chunk;
                    memcpy(&chunk, buffer, sizeof(chunk));
                    buffer += sizeof(chunk);
                    messageChunks[channelID][messageID].push_back(chunk);
                }
            }
        }

        return (buffer <= static_cast<const unsigned char*>(buf) + bufferSize);
    }

    size_t FlowCtrlProtocol::MessageChunks::BufferSize()
    {
        size_t bufferSize = 0;

        bufferSize += sizeof(size_t);   // Size
        bufferSize += sizeof(uint8_t);  // Version
        bufferSize += sizeof(uint8_t);  // Transmitter code
        bufferSize += sizeof(uint8_t);  // Channel count
        for (const auto& chunksMap : messageChunks)
        {
            bufferSize += sizeof(uint8_t);  // Channel ID
            bufferSize += sizeof(uint32_t); // Message count
            for (const auto& messageChunksMap : chunksMap.second)
            {
                bufferSize += sizeof(MessageID);    // Message ID
                uint32_t chunks = static_cast<uint32_t>(messageChunksMap.second.size());
                bufferSize += sizeof(chunks);       // Chunks count
                bufferSize += chunks * sizeof(Buffer::BufferChunk); // Chunks
            }
        }

        return bufferSize;
    }

    //--------------------------------------------------------------------------------------------------------------------
    // MessageMonitor
    //--------------------------------------------------------------------------------------------------------------------
    FlowCtrlProtocol::MessageMonitor::MessageMonitor()
    {
        Reset();
        m_StartTime = nimbus_high_precision_clock();
    }

    FlowCtrlProtocol::MessageMonitor::~MessageMonitor()
    {
    }

    void FlowCtrlProtocol::MessageMonitor::Reset()
    {
        for (uint8_t bucket = 0; bucket < Buckets::BUCKET_COUNT; ++bucket)
        {
            m_lostMessages[bucket] = 0;
            m_sentMessages[bucket] = 0;
        }
        m_lostMessagesIds.clear();
    }

    FlowCtrlProtocol::MessageMonitor::Buckets FlowCtrlProtocol::MessageMonitor::SizeToBucket(size_t messageSize) const
    {
        Buckets msgBucket;
        if (messageSize <= MinDatagramSize())
            msgBucket = Buckets::MSG_SIZE_0toMinSize;
        else if (messageSize <= KB(1))
            msgBucket = Buckets::MSG_SIZE_MinSizeto1KB;
        else if (messageSize <= KB(4))
            msgBucket = Buckets::MSG_SIZE_1KBto4KB;
        else if (messageSize <= KB(8))
            msgBucket = Buckets::MSG_SIZE_4to8KB;
        else if (messageSize <= KB(16))
            msgBucket = Buckets::MSG_SIZE_8to16KB;
        else if (messageSize <= KB(32))
            msgBucket = Buckets::MSG_SIZE_16to32KB;
        else if (messageSize <= KB(64))
            msgBucket = Buckets::MSG_SIZE_32to64KB;
        else
            msgBucket = Buckets::MSG_SIZE_OVER_64KB;

        return msgBucket;
    }

    size_t FlowCtrlProtocol::MessageMonitor::BucketSize(Buckets bucket) const
    {
        size_t bucketSize;
        switch (bucket)
        {
        case Buckets::MSG_SIZE_0toMinSize:
        case Buckets::MSG_SIZE_MinSizeto1KB:
            bucketSize = MinDatagramSize();
            break;
        case Buckets::MSG_SIZE_1KBto4KB:
            bucketSize = KB(1);
            break;
        case Buckets::MSG_SIZE_4to8KB:
            bucketSize = KB(4);
            break;
        case Buckets::MSG_SIZE_8to16KB:
            bucketSize = KB(8);
            break;
        case Buckets::MSG_SIZE_16to32KB:
            bucketSize = KB(16);
            break;
        case Buckets::MSG_SIZE_32to64KB:
            bucketSize = KB(32);
            break;
        case Buckets::MSG_SIZE_OVER_64KB:
        default:
            bucketSize = KB(64);
            break;
        }
        return bucketSize;
    }

    void FlowCtrlProtocol::MessageMonitor::AddLostMessage(size_t messageSize, uint16_t messageID)
    {
        if (m_lostMessagesIds.find(messageID) == m_lostMessagesIds.end())
        {
            Buckets msgBucket = SizeToBucket(messageSize);
            m_lostMessages[msgBucket]++;
            m_lostMessagesIds.insert(messageID);
        }
    }

    void FlowCtrlProtocol::MessageMonitor::AddSentMessage(size_t messageSize)
    {
        Buckets msgBucket = SizeToBucket(messageSize);
        m_sentMessages[msgBucket]++;
    }

    std::pair<bool, size_t> FlowCtrlProtocol::MessageMonitor::ProcessWhenTime(size_t maxFragmentSize)
    {
        m_FragmentSize = maxFragmentSize;
        std::pair<bool, size_t> tpResult = { false, m_FragmentSize };

        npts now = nimbus_high_precision_clock();
        npts dist = now - m_StartTime;
        if (dist / NIMBUS_SECOND > m_Interval && LostMessageCount() > m_MsgThreshold)
        {
            tpResult = Process();
            m_StartTime = nimbus_high_precision_clock();
            Reset();
        }

        return tpResult;
    }

    std::pair<bool, size_t> FlowCtrlProtocol::MessageMonitor::Process() const
    {
        double lostMsgsPercents[BUCKET_COUNT];
        for (uint8_t bucket = 0; bucket < BUCKET_COUNT; ++bucket)
        {
            size_t lostCount = m_lostMessages[bucket];
            size_t sentCount = m_sentMessages[bucket];
            lostMsgsPercents[bucket] = (sentCount > 0) ? ((static_cast<double>(lostCount) / sentCount) * 100) : 0;
        }

        return GetTurningPointMessageSize(lostMsgsPercents, BUCKET_COUNT);
    }

    std::pair<bool, size_t> FlowCtrlProtocol::MessageMonitor::GetTurningPointMessageSize(double* lostMessages, size_t size) const
    {
        size_t messageSize = m_FragmentSize;
        if (m_FragmentSize > MinDatagramSize())
        {
            double lostPercent = 0, minLostSoFar = 100;
            for (size_t bucket = 0; bucket < size; ++bucket)
            {
                lostPercent = lostMessages[bucket];
                if (lostPercent > minLostSoFar + m_TpThreshold)
                {
                    messageSize = BucketSize(Buckets((bucket > 0) ? bucket - 1 : bucket));
                    break;
                }
                minLostSoFar = (lostPercent < minLostSoFar) ? lostPercent : minLostSoFar;
            }
        }
        return std::make_pair(messageSize < m_FragmentSize, messageSize);
    }

    void FlowCtrlProtocol::MessageMonitor::ModifyInterval(int64_t value)
    {
        m_Interval = static_cast<uint16_t>(value);
    }

    void FlowCtrlProtocol::MessageMonitor::ModifyLostMsgCountThreshold(int64_t value)
    {
        m_MsgThreshold = static_cast<uint16_t>(value);
    }

    void FlowCtrlProtocol::MessageMonitor::ModifyDecisionThreshold(int64_t value)
    {
        m_TpThreshold = static_cast<uint16_t>(value);
    }

} // namespace nsdk::transport_nimbus
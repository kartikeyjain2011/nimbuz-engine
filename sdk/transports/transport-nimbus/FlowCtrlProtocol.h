/*
 * NimbusStream SDK — Flow Control Protocol
 *
 * File #3 of 38 — Section 2: transport-nimbus
 * AMD reference: sdk/transports/transport-amd/FlowCtrlProtocol.h
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * AMD's FlowCtrlProtocol.h defines:
 *   - FlowCtrlProtocol: UDP datagram fragmentation/reassembly protocol
 *     - Fragment: header + payload for a single datagram fragment
 *     - Buffer: reassembly buffer for incoming fragments
 *     - MessageChunks: tracks missing chunks for retransmission
 *     - MessageMonitor: monitors lost messages for adaptive fragment sizing
 *     - ProcessIncomingCallback / ProcessOutgoingCallback
 *   - StreamFlowCtrlProtocol: TCP stream-based flow control (no fragmentation)
 *
 * NimbusStream changes:
 *   - npts → npts, int64_t → int64_t
 *   - std::recursive_mutex → std::recursive_mutex
 *   - nsdk::net::Socket::Address → NSocketAddress (forward-declared)
 *   - nsdk::net::Socket::Result → NSocketResult enum
 *   - nsdk::net::StreamSocket → NStreamSocket (forward-declared)
 *   - NSDK_MILLISECOND → NIMBUS_MILLISECOND (10000 = 100ns units)
 *   - Same fragmentation logic, same protocol versions, same wire format
 *
 * MIT License
 * Copyright (c) 2025 NimbusPlay. All rights reserved.
 */

#pragma once

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
#endif

#include "Channels.h"
#include "../transport-common/CodecDescriptor.h"

#include "net/Socket.h"
#include "net/SocketAddress.h"
#include "net/TCPSocket.h"
#include "net/UDPSocket.h"
#include "net/SocketPoller.h"

#ifdef _WIN32
    #include <winsock2.h>
#else
    #include <arpa/inet.h>
#endif

#include <map>
#include <list>
#include <memory>
#include <mutex>
#include <cstdint>
#include <unordered_set>

namespace nsdk::transport_nimbus
{
    // Type aliases for net layer types — fully qualified to avoid
    // ambiguity with nsdk::transport_nimbus::net:: (which doesn't exist).
    using NSocketAddress = ::nsdk::net::Address;

    // Time constant: 1 millisecond in 100-nanosecond units (matches AMD's NSDK_MILLISECOND)
    constexpr npts NIMBUS_MILLISECOND = 10000;

    // Socket operation result
    enum class NSocketResult
    {
        OK,
        FAIL,
        WOULD_BLOCK,
        TIMEOUT,
        CONNECTION_CLOSED
    };

    // =========================================================================
    // FlowCtrlProtocol — UDP datagram fragmentation and reassembly
    //
    // AMD: nsdk::transport_amd::FlowCtrlProtocol
    //   - Fragments large messages into UDP-safe datagrams
    //   - Reassembles fragments on the receiving side
    //   - Tracks missing fragments and requests retransmission
    //   - Monitors message loss for adaptive fragment sizing
    //   - Protocol versions 1-3 (current = 3)
    //
    // NimbusStream: Same wire format and protocol logic. This is used for
    // the legacy UDP/TCP transport path. WebRTC transport uses its own
    // SCTP-based DataChannel fragmentation instead.
    // =========================================================================

    class FlowCtrlProtocol
    {
    public:
        typedef std::unique_ptr<FlowCtrlProtocol> Ptr;

        static constexpr int32_t PROTOCOL_VERSION_UNSUPPORTED = 0;
        static constexpr int32_t PROTOCOL_VERSION_CURRENT = 3;
        static constexpr int32_t PROTOCOL_VERSION_MIN = 3;

        static constexpr size_t MAX_DATAGRAM_SIZE = size_t(65507);

        static constexpr size_t IP_MSS_SIZE = size_t(576);
        static constexpr size_t IP_MAX_HEADER_LEN = size_t(60);
        static constexpr size_t UDP_MSS_SIZE = size_t(IP_MSS_SIZE - (IP_MAX_HEADER_LEN + size_t(8)));
        static constexpr size_t UDP_MAX_MSS_SIZE_WITH_NO_FRAGMENTATION = size_t(1472);
        static constexpr size_t TCP_MSS_SIZE = size_t(IP_MSS_SIZE - (20 + 20));

        enum class Result
        {
            OK,
            FAIL,
            NOT_INITIALIZED,
            INVALID_ARG,
            INCOMPLETE_FRAGMENT
        };

        typedef uint16_t MessageID;

#pragma pack(push, 1)
        struct FragmentHeader
        {
            MessageID   m_MessageID;
            uint32_t    m_MessageSize;
            uint32_t    m_FragmentOffset;
            uint32_t    m_FragmentSize;
            uint8_t     m_ChannelID;
        };
#pragma pack(pop)

    public:
        uint32_t MaxSupportedVersion(uint32_t minLocal, uint32_t maxLocal,
                                     uint32_t minRemote, uint32_t maxRemote) const noexcept;

        FlowCtrlProtocol() = delete;
        FlowCtrlProtocol(uint32_t version);
        virtual ~FlowCtrlProtocol() noexcept;

        inline void     EnableProfile(bool bEnable) { m_bEnableProfile = bEnable; }
        inline bool     GetEnableProfile() const { return m_bEnableProfile; }
        uint32_t        GetVersion() { return m_version; }
        void            UpgradeProtocol(uint32_t upgradeVersion);

        void ModifyInterval(int64_t value);
        void ModifyLostMsgCountThreshold(int64_t value);
        void ModifyDecisionThreshold(int64_t value);

        // -----------------------------------------------------------------
        // Fragment — a single datagram fragment
        // -----------------------------------------------------------------

        class Fragment
        {
        public:
            Fragment();
            Fragment(Fragment&& other) noexcept;
            Fragment(MessageID messageID, const void* messageData, uint32_t messageSize,
                     uint32_t fragmentOffset, uint32_t fragmentSize, uint8_t channelID);
            ~Fragment() noexcept;

            Result ParseFromBuffer(const void* buf, size_t bufSize);

            Fragment& operator=(Fragment&& other) noexcept;

            inline MessageID    GetMessageID() const        { return ntohs(reinterpret_cast<const FragmentHeader*>(m_Buf)->m_MessageID); }
            inline uint32_t     GetFragmentOffset() const   { return ntohl(reinterpret_cast<const FragmentHeader*>(m_Buf)->m_FragmentOffset); }
            inline uint32_t     GetFragmentSize() const     { return ntohl(reinterpret_cast<const FragmentHeader*>(m_Buf)->m_FragmentSize); }
            inline uint32_t     GetMessageSize() const      { return ntohl(reinterpret_cast<const FragmentHeader*>(m_Buf)->m_MessageSize); }
            inline uint8_t      GetChannelID() const        { return reinterpret_cast<const FragmentHeader*>(m_Buf)->m_ChannelID; }
            inline const void*  GetFragmentData() const     { return m_Buf + sizeof(FragmentHeader); }

            inline const void*  GetDataToSend() const       { return m_Buf; }
            inline size_t       GetSizeToSend() const       { return sizeof(FragmentHeader) + GetFragmentSize(); }
            static size_t       GetSizeOfFragmentHeader()   { return sizeof(FragmentHeader); }

        private:
            Fragment(const Fragment&) = delete;
            Fragment& operator=(const Fragment&) = delete;
            void ReleaseIfNecessary();

            unsigned char*  m_Buf = nullptr;
            bool            m_Allocated = false;
        };

        // -----------------------------------------------------------------
        // Buffer — reassembly buffer for incoming message fragments
        // -----------------------------------------------------------------

        class ProcessIncomingCallback;
        class Buffer
        {
        public:
            typedef std::shared_ptr<Buffer> Ptr;

            struct BufferChunk
            {
                BufferChunk(size_t ofs = 0, size_t sz = 0) : offset(ofs), size(sz) {}
                size_t offset;
                size_t size;
            };
            typedef std::list<BufferChunk> BufferChunks;

        public:
            Buffer(size_t size, const NSocketAddress& receivedFrom, uint8_t channelID);
            ~Buffer();

            const NSocketAddress&   GetPeerAddress() const;
            inline const unsigned char* GetData() const { return m_Buf; }
            inline size_t           GetSize() const { return m_Size; }
            inline npts             GetLastUpdateTime() const { return m_LastUpdated; }
            inline size_t           GetBytesRemaining() const { return m_BytesRemaining; }
            inline uint8_t          GetChannelID() const { return m_ChannelID; }
            inline void             UpdateTime(npts pts) { m_LastUpdated = pts; }

            bool AddFragment(size_t ofs, const void* const buf, size_t size);
            void AddBuffer(size_t ofs, const void* const buf, size_t size);
            bool GetMissingChunks(BufferChunks& chunks) const;

        private:
            Buffer(const Buffer&) = delete;
            Buffer& operator=(const Buffer&) = delete;

            void UpdateBufferChunks(size_t offset, size_t size);
            void ClearBufferChunks() { m_BufferChunks.clear(); }

            unsigned char*      m_Buf = nullptr;
            size_t              m_Size = 0;
            size_t              m_BytesRemaining = 0;
            npts                m_LastUpdated = 0;
            uint8_t             m_ChannelID = 0;
            BufferChunks        m_BufferChunks;
        };

        // -----------------------------------------------------------------
        // MessageChunks — tracks missing chunks for retransmission
        // -----------------------------------------------------------------

        struct MessageChunks
        {
            typedef std::shared_ptr<unsigned char> BufPtr;
            typedef std::pair<BufPtr, size_t> Buf;
            typedef std::map<MessageID, Buffer::BufferChunks> MessageChunksMap;
            typedef std::map<uint8_t, MessageChunksMap> ChunksMap;

            MessageChunks() {}

            inline void AddChunk(uint8_t channelID, MessageID messageID, size_t offset, size_t size)
            { messageChunks[channelID][messageID].push_back(Buffer::BufferChunk(offset, size)); }

            inline Buffer::BufferChunks& Chunks(uint8_t channelID, MessageID messageID)
            { return messageChunks[channelID][messageID]; }

            bool HasChunk() const;
            Buf Pack();
            bool Unpack(const void* buf);
            size_t BufferSize();

            ChunksMap messageChunks;
        };

        struct BufferFragment
        {
            BufferFragment() : buf(nullptr), bufSize(0), id(0), sizeSoFar(0) {}
            void Reset() { buf.reset(); bufSize = 0; id = 0; sizeSoFar = 0; }
            bool Complete() { return (sizeSoFar == bufSize); }

            MessageChunks::BufPtr buf;
            size_t      bufSize;
            MessageID   id;
            size_t      sizeSoFar;
        };

        // -----------------------------------------------------------------
        // Callbacks
        // -----------------------------------------------------------------

        class ProcessIncomingCallback
        {
        public:
            enum class ReleaseReason { RELEASED, PURGED };

            virtual void OnCompleteMessage(MessageID msgID, const void* buf, size_t size,
                                           const NSocketAddress& receivedFrom, uint8_t optional) = 0;
            virtual NSocketResult OnRequestFragment(const Fragment& fragment) = 0;
        };

        class ProcessOutgoingCallback
        {
        public:
            virtual NSocketResult OnFragmentReady(const Fragment& fragment, bool last) = 0;
            virtual void OnSetMaxFragmentSize(size_t fragmentSize) = 0;
        };

        // -----------------------------------------------------------------
        // MessageMonitor — monitors lost messages for adaptive sizing
        // -----------------------------------------------------------------

        class MessageMonitor
        {
        public:
            enum Buckets
            {
                MSG_SIZE_0toMinSize,
                MSG_SIZE_MinSizeto1KB,
                MSG_SIZE_1KBto4KB,
                MSG_SIZE_4to8KB,
                MSG_SIZE_8to16KB,
                MSG_SIZE_16to32KB,
                MSG_SIZE_32to64KB,
                MSG_SIZE_OVER_64KB,
                BUCKET_COUNT
            };

            MessageMonitor();
            ~MessageMonitor();

            void AddLostMessage(size_t messageSize, uint16_t messageID);
            void AddSentMessage(size_t messageSize);
            std::pair<bool, size_t> ProcessWhenTime(size_t maxFragmentSize);
            std::pair<bool, size_t> Process() const;
            inline size_t LostMessageCount() const { return m_lostMessagesIds.size(); }

            void ModifyInterval(int64_t value);
            void ModifyLostMsgCountThreshold(int64_t value);
            void ModifyDecisionThreshold(int64_t value);

            typedef std::unordered_set<uint16_t> LostMessageIds;

        private:
            void Reset();
            Buckets SizeToBucket(size_t messageSize) const;
            size_t BucketSize(Buckets bucket) const;
            std::pair<bool, size_t> GetTurningPointMessageSize(double* lostMessages, size_t size) const;
            inline size_t KB(size_t kbVal) const { return ((size_t)(kbVal) << 10); }
            inline size_t MinDatagramSize() const { return 508; }

            size_t          m_lostMessages[size_t(Buckets::BUCKET_COUNT)];
            size_t          m_sentMessages[size_t(Buckets::BUCKET_COUNT)];
            LostMessageIds  m_lostMessagesIds;
            size_t          m_FragmentSize = 0;
            npts            m_StartTime = 0;
            uint16_t        m_Interval = 10;
            uint16_t        m_MsgThreshold = 10;
            uint16_t        m_TpThreshold = 20;
        };

        // -----------------------------------------------------------------
        // Core protocol methods
        // -----------------------------------------------------------------

        Result ProcessFragment(const void* buf, uint32_t bufSize, const NSocketAddress& receivedFrom,
                               ProcessIncomingCallback& incomingCallback,
                               ProcessOutgoingCallback* outgoingCallback = nullptr);

        NSocketResult FragmentMessage(const void* buf, uint32_t bufSize, uint32_t maxFragmentSize,
                                      uint8_t channelID, ProcessOutgoingCallback& onFragmentReadyCB,
                                      uint32_t& bytesSent);

        NSocketResult FragmentStoredMessage(const unsigned char* msgBuf, MessageID messageID,
                                            uint32_t messageSize, size_t offset, size_t messageChunkSize,
                                            uint32_t maxFragmentSize, uint8_t channelID,
                                            ProcessOutgoingCallback& onFragmentReadyCB);

        bool TickNotify(ProcessIncomingCallback& callback);
        bool TickNotify(ProcessIncomingCallback& callback, uint8_t channelID);

    protected:
        void PurgeStaleBuffers(uint8_t channelID);
        bool PromoteMessage(ProcessIncomingCallback& callback, uint8_t channelID);
        static int CalcDistance(MessageID from, MessageID to);
        void Init(uint32_t version, bool bEnableProfile = false);

        void StoreOutgoingMessage(MessageID messageID, const void* message,
                                  uint32_t messageSize, uint8_t channelID);
        void RequestMissingFragments(MessageChunks& missingChunks,
                                     ProcessIncomingCallback& processIncomingCallback);
        void RequestMissingChunks(uint8_t channelID, MessageID currMessageID,
                                  ProcessIncomingCallback& processIncomingCallback);
        bool RequestMissingMessages(uint8_t channelID, MessageID currMessageID,
                                    bool bMessageComplete, ProcessIncomingCallback& incomingCallback);
        bool WaitingForRequestedMessages(uint8_t channelID) const;
        Result ProcessMissingFragmentsRequest(const Fragment& fragment,
                                              ProcessOutgoingCallback* outgoingCallback);
        NSocketResult SendMissingFragments(const void* chunksData,
                                           ProcessOutgoingCallback& onFragmentReadyCB);

        static const npts msgFlushTimeoutInPts = 150 * NIMBUS_MILLISECOND;

        typedef std::map<MessageID, Buffer::Ptr> MessageMap;
        typedef std::list<MessageMap::iterator> MessageMapIts;
        typedef std::map<MessageID, bool> MessageMarksMap;

        static const uint16_t sSentMsgHistoryLimit = 10;

        uint8_t         m_maxChannelID = 0;
        MessageMap      m_IncomingMessages[static_cast<size_t>(Channel::CHANNELS_COUNT)];
        MessageID       m_CurMessageID[static_cast<size_t>(Channel::CHANNELS_COUNT)];
        MessageID       m_LastMessageID[static_cast<size_t>(Channel::CHANNELS_COUNT)];
        MessageMap      m_OutgoingMessages[static_cast<size_t>(Channel::CHANNELS_COUNT)];
        MessageMapIts   m_OutgoingMessagesIts[static_cast<size_t>(Channel::CHANNELS_COUNT)];
        MessageMarksMap m_RequestedMissingID[static_cast<size_t>(Channel::CHANNELS_COUNT)];

        bool            m_bEnableProfile = false;
        uint32_t        m_version = 0;
        // AMD uses AMFCriticalSection which is recursive. We must match this
        // because FragmentMessage() acquires m_outgoingCs then calls
        // StoreOutgoingMessage() which re-acquires the same lock.
        std::recursive_mutex  m_outgoingCs;
        std::recursive_mutex  m_incomingCs;
        bool            m_bFirstMessage;
        npts            m_lastMsgRecievedClock;
        size_t          m_MaxFragmentSize;
        BufferFragment  m_FragmentBuffer;
        MessageMonitor  m_MessageMonitor;
    };

    // =========================================================================
    // StreamFlowCtrlProtocol — TCP stream-based flow control
    //
    // AMD: nsdk::transport_amd::StreamFlowCtrlProtocol
    //   - No fragmentation needed (TCP handles it)
    //   - Prepends StreamMessageHeader (size + channelID + msgID)
    //   - ReadAndProcess reads from StreamSocket
    //   - PrepareMessage serializes for sending
    // =========================================================================

    class StreamFlowCtrlProtocol
    {
    public:
        enum class Result
        {
            OK,
            FAIL,
            TIMEOUT,
            CONNECTION_TERMINATED,
        };

#pragma pack(push, 1)
        struct StreamMessageHeader
        {
            uint32_t                    m_MsgSize;
            uint8_t                     m_ChannelID;
            FlowCtrlProtocol::MessageID m_MsgID;
        };
#pragma pack(pop)

    public:
        StreamFlowCtrlProtocol();
        virtual ~StreamFlowCtrlProtocol();

        inline size_t   GetReceiveSize() const { return m_InMsgSize; }
        inline size_t   GetSendSize() const { return sizeof(StreamMessageHeader) + m_OutMsgSize; }
        inline Channel  GetChannel() const { return static_cast<Channel>(m_ChannelID); }
        inline const uint8_t* GetSendBuffer() const { return m_SendBuf.get(); }
        inline const uint8_t* GetReceiveBuffer() const { return m_RecvBuf.get(); }
        inline FlowCtrlProtocol::MessageID GetMsgID() const { return m_MsgID; }

        Result ReadAndProcess(::nsdk::net::TCPSocket* socket, bool& msgIsComplete);
        FlowCtrlProtocol::MessageID PrepareMessage(Channel channel, const void* msg, size_t msgSize);

    private:
        FlowCtrlProtocol::MessageID m_CurMessageID = 0;

        bool        m_NewIncomingMessage = true;
        size_t      m_CurIncomingOffset = 0;
        size_t      m_InMsgSize = 0;
        size_t      m_OutMsgSize = 0;

        uint8_t     m_ChannelID = 0;
        FlowCtrlProtocol::MessageID m_MsgID = 0;

        std::unique_ptr<uint8_t[]>  m_RecvBuf;
        size_t                      m_RecvBufSize = 0;
        std::unique_ptr<uint8_t[]>  m_SendBuf;
        size_t                      m_SendBufSize = 0;
    };

} // namespace nsdk::transport_nimbus

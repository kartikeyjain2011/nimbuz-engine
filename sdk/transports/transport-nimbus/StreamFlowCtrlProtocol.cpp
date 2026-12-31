/*
 * NimbusStream SDK — Stream Flow Control Protocol (TCP)
 * AMD ref: transport-amd/StreamFlowCtrlProtocol.cpp (151 lines)
 * Namespace: nsdk::transport_nimbus
 *
 * TCP stream message framing: PrepareMessage serializes channel + size + msgID
 * into a header, ReadAndProcess reads header then body incrementally from
 * a stream socket, handling partial reads and connection errors.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "FlowCtrlProtocol.h"
#include "NLog.h"

#include <cstring>

#ifdef _WIN32
    #include <winsock2.h>
#else
    #include <arpa/inet.h>
#endif

namespace
{
    static constexpr const char* LOG_TAG = "StreamFlowCtrlProtocol";
}

namespace nsdk::transport_nimbus
{
    // ─────────────────────────────────────────────────────────────────────────
    // StreamFlowCtrlProtocol
    // ─────────────────────────────────────────────────────────────────────────

    StreamFlowCtrlProtocol::StreamFlowCtrlProtocol()
    {
    }

    StreamFlowCtrlProtocol::~StreamFlowCtrlProtocol()
    {
    }

    FlowCtrlProtocol::MessageID StreamFlowCtrlProtocol::PrepareMessage(
        Channel channel, const void* msg, size_t msgSize)
    {
        if (msgSize == 0)
        {
            NLog::Warning(LOG_TAG, "PrepareMessage: 0 message size");
        }

        static FlowCtrlProtocol::MessageID msgID = 0;

        StreamMessageHeader header;
        header.m_ChannelID = static_cast<uint8_t>(channel);
        header.m_MsgSize   = htonl(static_cast<uint32_t>(msgSize));
        header.m_MsgID     = htons(msgID);

        size_t newSize = msgSize + sizeof(header);
        if (newSize > m_SendBufSize)
        {
            m_SendBuf.reset(new uint8_t[newSize]);
            m_SendBufSize = newSize;
        }

        m_OutMsgSize = msgSize;
        std::memcpy(m_SendBuf.get(), &header, sizeof(header));
        std::memcpy(m_SendBuf.get() + sizeof(header), msg, msgSize);

        return msgID++;
    }

    StreamFlowCtrlProtocol::Result StreamFlowCtrlProtocol::ReadAndProcess(
        ::nsdk::net::TCPSocket* socket, bool& msgIsComplete)
    {
        Result result = Result::FAIL;
        size_t receivedSize = 0;
        ::nsdk::net::SocketResult socketResult = ::nsdk::net::SocketResult::OK;

        StreamMessageHeader header;

        // Read header if starting a new message
        if (m_NewIncomingMessage)
        {
            socketResult = socket->ReceiveAll(
                &header, sizeof(header));

            if (socketResult != ::nsdk::net::SocketResult::OK)
            {
                m_InMsgSize = 0;
                NLog::Warning(LOG_TAG,
                    "ReadAndProcess: Failed to read message header");
            }
            else
            {
                m_NewIncomingMessage = false;
                m_CurIncomingOffset = 0;
                m_InMsgSize = ntohl(header.m_MsgSize);
                m_MsgID     = ntohs(header.m_MsgID);
                m_ChannelID = header.m_ChannelID;

                if (m_InMsgSize > m_RecvBufSize)
                {
                    m_RecvBuf.reset(new uint8_t[m_InMsgSize]);
                    m_RecvBufSize = m_InMsgSize;
                }
                msgIsComplete = false;
            }
        }

        // Read body incrementally
        if (m_InMsgSize > 0)
        {
            result = Result::OK;
            receivedSize = 0;

            socketResult = socket->Receive(
                m_RecvBuf.get() + m_CurIncomingOffset,
                m_InMsgSize - m_CurIncomingOffset,
                &receivedSize);

            if (socketResult != ::nsdk::net::SocketResult::OK)
            {
                NLog::Error(LOG_TAG,
                    "ReadAndProcess: Failed to read message body");
                m_NewIncomingMessage = true; // abandon current
                result = Result::OK;
            }
            else if (receivedSize > 0)
            {
                m_CurIncomingOffset += receivedSize;

                if (m_CurIncomingOffset == m_InMsgSize)
                {
                    // Complete message received
                    msgIsComplete = true;
                    m_NewIncomingMessage = true;
                    result = Result::OK;
                }
                else
                {
                    msgIsComplete = false;
                }
            }
        }

        // Map socket errors to flow control results
        if (socketResult != ::nsdk::net::SocketResult::OK)
        {
            switch (socketResult)
            {
            case ::nsdk::net::SocketResult::CONNECTION_RESET:
                result = Result::CONNECTION_TERMINATED;
                break;
            case ::nsdk::net::SocketResult::CONNECTION_TIMEOUT:
            case ::nsdk::net::SocketResult::BUSY:
            case ::nsdk::net::SocketResult::IN_USE:
                result = Result::TIMEOUT;
                break;
            default:
                result = Result::CONNECTION_TERMINATED;
                break;
            }
        }

        return result;
    }

} // namespace nsdk::transport_nimbus

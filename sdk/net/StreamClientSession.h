/*
 * NimbusStream SDK — TCP Stream Client Session
 * AMD ref: sdk/net/StreamClientSession.h (ssdk::net::StreamClientSession)
 * Namespace: nsdk::net
 *
 * TCP-specific client session. Implements ProcessIncomingMessages()
 * with length-prefixed message framing over a reliable stream.
 * Subclasses implement OnDataReceived() to handle complete messages.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#include "ClientSession.h"
#include "TCPSocket.h"

#include <vector>
#include <thread>
#include <atomic>

namespace nsdk::net
{
    class StreamClientSession : public ClientSession
    {
    public:
        typedef std::shared_ptr<StreamClientSession> Ptr;

        virtual ~StreamClientSession();

        /// Start the background receive thread.
        void StartReceiveLoop();

        /// Stop the background receive thread.
        void StopReceiveLoop();

        /// Send a length-prefixed message over the TCP stream.
        SocketResult SendMessage(const void* data, size_t size);

    protected:
        StreamClientSession(Socket* socket, const Address& peer, size_t receiveBufSize);

        /// Called when a complete framed message has been received.
        /// @param data     Pointer to the message payload (after length prefix).
        /// @param size     Size of the message payload in bytes.
        virtual Result OnDataReceived(const void* data, size_t size) = 0;

        /// Implements the stream-specific receive logic.
        Result ProcessIncomingMessages() override;

    private:
        void ReceiveThreadFunc();

        /// Accumulation buffer for partial reads (TCP stream reassembly).
        std::vector<char>   m_FrameBuffer;
        std::thread         m_ReceiveThread;
        std::atomic<bool>   m_ReceiveRunning{false};
    };

} // namespace nsdk::net

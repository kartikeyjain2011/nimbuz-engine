/*
 * NimbusStream SDK — Stream Subscription Tracking
 *
 * File #4 of 38 — Section 2: transport-nimbus
 * AMD reference: sdk/transports/transport-amd/Subscriber.h
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * AMD's Subscriber.h defines:
 *   - Subscriber class: per-client subscriber state
 *   - Tracks video/audio init ack, IDR requests, encryption, statistics
 *   - LocalToRemoteTimeMapping for clock synchronization
 *   - Inherits nsdk::transport_common::Transport
 *
 * NimbusStream changes:
 *   - void* → removed (not needed for subscriber state)
 *   - std::recursive_mutex → std::recursive_mutex
 *   - npts → npts
 *   - amf::AMFPropertyStorage → NPropertyStorage (forward-declared)
 *   - NCtlEvent → nsdk::NCtlEvent
 *   - NCipher → NCipher (forward-declared)
 *   - NHighPrecisionClock() → NHighPrecisionClock()
 *   - Same subscriber lifecycle, same statistics tracking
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

#include "../transport-common/ServerTransport.h"
#include "TransportSession.h"
#include "../../util/encryption/NCipher.h"

#include <list>
#include <map>
#include <mutex>
#include <string>
#include <memory>
#include <cstdint>

namespace nsdk::transport_nimbus
{
    // Forward declarations
    class NPropertyStorage;
    class DeviceEvent;
    class Statistics;

    // Stats property map — replaces AMD's AMFPropertyStorage for statistics
    typedef std::map<std::string, float> StatsPropertyMap;

    // High-precision clock (returns npts in 100-nanosecond units)
    npts NHighPrecisionClock();

    // =========================================================================
    // Subscriber — per-client subscriber state
    //
    // AMD: nsdk::transport_amd::Subscriber
    //   - Wraps a Session + AMFContext
    //   - Tracks subscriber ID, session ID, IP address, platform
    //   - Manages video/audio init ack state
    //   - Handles IDR frame requests
    //   - Collects per-subscriber statistics
    //   - Manages encryption cipher per subscriber
    //   - Tracks local-to-remote time mapping for latency calculation
    // =========================================================================

    class Subscriber : public transport_common::Transport
    {
    public:
        Subscriber(Session::Ptr pClientSession);
        virtual ~Subscriber();

        typedef std::shared_ptr<Subscriber> Ptr;

        // Subscriber identity
        virtual const char* GetID() const;
        virtual const char* GetSessionID() const;
        virtual const char* GetSubscriberIPAddress() const;
        virtual const char* GetSubscriberPlatform() const;

        virtual void SetID(const char* pID);
        virtual transport_common::Result SetSessionID(const char* sessionID);
        virtual transport_common::Result SetSubscriberPlatformInfo(const char* platform);

        // Message transmission
        virtual transport_common::Result TransmitMessage(const void* msg, size_t msgLength);
        virtual transport_common::Result TransmitMessage(Channel channel, const void* msg, size_t msgLen);

        // Client role
        inline transport_common::ServerTransport::ConnectionManagerCallback::ClientRole GetRole() const noexcept { return m_Role; }
        inline void SetRole(transport_common::ServerTransport::ConnectionManagerCallback::ClientRole role) { m_Role = role; }

        // Statistics
        virtual transport_common::Result GetSessionStatistics(StatsPropertyMap* pStatistics);
        virtual transport_common::Result OnEvent(DeviceEvent& data, size_t dataSize);
        transport_common::Result SendEvent(const char* id, const NCtlEvent* pEvent);

        // Session access
        Session* GetSession() { return m_pClientSession.get(); }
        void SetSession(Session::Ptr session) { m_pClientSession = session; }

        // Encryption
        void SetCipher(std::shared_ptr<NCipher> pCipher);
        transport_common::Result GetCipher(std::shared_ptr<NCipher>* pCipher) const;
        void AddDecryptionTime(npts decryptTime);

        // Audio
        void OnAudioInMessage(uint8_t opcode, const void* msg, size_t len,
                              transport_common::SessionHandle session,
                              transport_common::ServerTransport::AudioReceiverCallback* pARCallback);
        void OnUserDefinedMessage(const void* message, size_t messageSize);

        // IDR frame management
        inline void ForceIDRFrame() { std::lock_guard<std::recursive_mutex> lock(m_Guard); ++m_ForceIDRReqCnt; }
        inline bool IsWaitingForIDR() const { std::lock_guard<std::recursive_mutex> lock(m_Guard); return m_WaitingForIDR; }
        inline void WaitForIDR(bool wait) { std::lock_guard<std::recursive_mutex> lock(m_Guard); m_WaitingForIDR = wait; }

        // Video init ack
        inline bool WaitForVideoInitAck() const { std::lock_guard<std::recursive_mutex> lock(m_Guard); return m_WaitForVideoInitAck; }
        inline void WaitForVideoInitAck(bool wait) { std::lock_guard<std::recursive_mutex> lock(m_Guard); m_WaitForVideoInitAck = wait; }
        inline npts GetLastVideoInitAckReceived() const { std::lock_guard<std::recursive_mutex> lock(m_Guard); return m_LastVideoInitIDReceived; }
        inline void SetLastVideoInitAckReceived(npts id) { std::lock_guard<std::recursive_mutex> lock(m_Guard); m_LastVideoInitIDReceived = id; }
        inline npts GetLastVideoInitSentTime() const { std::lock_guard<std::recursive_mutex> lock(m_Guard); return m_LastVideoInitSentTime; }
        inline void SetVideoInitSentTime(npts timestamp) { std::lock_guard<std::recursive_mutex> lock(m_Guard); m_LastVideoInitSentTime = timestamp; }

        // Audio init ack
        inline bool WaitForAudioInitAck() const { std::lock_guard<std::recursive_mutex> lock(m_Guard); return m_WaitForAudioInitAck; }
        inline void WaitForAudioInitAck(bool wait) { std::lock_guard<std::recursive_mutex> lock(m_Guard); m_WaitForAudioInitAck = wait; }
        inline npts GetLastAudioInitAckReceived() const { std::lock_guard<std::recursive_mutex> lock(m_Guard); return m_LastAudioInitIDReceived; }
        inline void SetLastAudioInitAckReceived(npts id) { std::lock_guard<std::recursive_mutex> lock(m_Guard); m_LastAudioInitIDReceived = id; }
        inline void SetAudioInitSentTime(npts timestamp) { std::lock_guard<std::recursive_mutex> lock(m_Guard); m_LastAudioInitSentTime = timestamp; }

        // Stereo
        inline void SetEncoderStereo(bool stereo) { std::lock_guard<std::recursive_mutex> lock(m_Guard); m_EncoderStereo = stereo; }

        // Activity tracking (for session timeout monitoring)
        inline npts GetLastActivityTime() const { std::lock_guard<std::recursive_mutex> lock(m_Guard); return m_LastActivityTime; }
        inline void SetLastActivityTime(npts time) { std::lock_guard<std::recursive_mutex> lock(m_Guard); m_LastActivityTime = time; }

        void UpdateStatsFromClient(const Statistics& stat);

    protected:
        void AddRemoteTimestamp(const DeviceEvent& event);
        void AddRemoteTimestamp(npts local, npts remote);
        void UpdateLocalStats();

        class LocalToRemoteTimeMapping
        {
        public:
            typedef std::list<LocalToRemoteTimeMapping> Collection;

            LocalToRemoteTimeMapping() = default;
            LocalToRemoteTimeMapping(npts remote) : m_Remote(remote) {}
            LocalToRemoteTimeMapping(npts local, npts remote) : m_Remote(remote), m_Local(local) {}

            inline npts GetLocalTime() const noexcept { return m_Local; }
            inline npts GetRemoteTime() const noexcept { return m_Remote; }

        private:
            npts m_Local = NHighPrecisionClock();
            npts m_Remote = 0LL;
        };

    private:
        mutable std::recursive_mutex              m_Guard;
        Session::Ptr                    m_pClientSession;
        std::shared_ptr<NCipher>        m_pCipher;
        LocalToRemoteTimeMapping::Collection m_LocalToRemoteTimeMap;
        StatsPropertyMap                m_Stats;

        std::string     m_ID;
        std::string     m_SessionID;
        std::string     m_SubscriberIPAddress;
        std::string     m_UserPlatform;

        bool    m_WaitForVideoInitAck = false;
        bool    m_WaitForAudioInitAck = false;

        transport_common::ServerTransport::ConnectionManagerCallback::ClientRole m_Role =
            transport_common::ServerTransport::ConnectionManagerCallback::ClientRole::CONTROLLER;

        // Statistics
        npts        m_VideoTxTimeAccum = 0;
        uint64_t    m_VideoTxCnt = 0;
        uint64_t    m_VideoBytesTx = 0;
        npts        m_AudioTxTimeAccum = 0;
        uint64_t    m_AudioTxCnt = 0;
        uint64_t    m_AudioRxCnt = 0;
        uint64_t    m_AudioBytesTx = 0;
        uint64_t    m_AudioBytesRx = 0;
        npts        m_CtrlTxTimeAccum = 0;
        uint64_t    m_CtrlTxCnt = 0;
        uint64_t    m_CtrlRxCnt = 0;
        uint64_t    m_CtrlBytesTx = 0;
        uint64_t    m_CtrlBytesRx = 0;
        npts        m_UserTxTimeAccum = 0;
        uint64_t    m_UserTxCnt = 0;
        uint64_t    m_UserRxCnt = 0;
        uint64_t    m_UserBytesTx = 0;
        uint64_t    m_UserBytesRx = 0;
        npts        m_TotalTxTimeAccum = 0;
        uint64_t    m_TotalTxCnt = 0;
        uint64_t    m_TotalRxCnt = 0;
        uint64_t    m_TotalBytesTx = 0;
        int64_t     m_SlowSendCnt = 0;
        npts        m_WorstSendTime = 0;
        npts        m_StatTime = 0;
        bool        m_EncoderStereo = false;
        npts        m_EncryptTimeAccum = 0;
        npts        m_DecryptTimeAccum = 0;
        int64_t     m_ForceIDRReqCnt = 0;
        bool        m_WaitingForIDR = true;
        npts        m_LastVideoInitIDReceived = 0;
        npts        m_LastVideoInitSentTime = 0;
        npts        m_LastAudioInitIDReceived = 0;
        npts        m_LastAudioInitSentTime = 0;
        npts        m_LastActivityTime = 0;
    };

} // namespace nsdk::transport_nimbus

/*
 * NimbusStream SDK — Device Event Message
 *
 * AMD reference: sdk/transports/transport-amd/messages/sensors/DeviceEvent.h (116 lines)
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * AMD's DeviceEvent.h defines:
 *   - DeviceEvent: input device event message with inner classes:
 *     - Pose: orientation/position/velocity/acceleration for VR/trackable devices
 *     - DataElement: typed data element with flags and timestamp
 *   - TrackableDeviceDisconnected: notification when a trackable device disconnects
 *   - DataCollection: vector of (id, Data) pairs for batched events
 *
 * NimbusStream changes:
 *   - NPose -> NPose (our math types)
 *   - Quaternion -> NQuaternion, Vector -> NVector
 *   - JSONParser -> nlohmann::json
 *   - NVariant -> NVariant (std::variant-based)
 *   - npts -> npts
 *   - Same wire format: [opcode byte][JSON payload]
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
#endif

#include "transports/transport-nimbus/messages/Message.h"
#include "transports/transport-common/Transport.h"
#include "transports/transport-common/Controller.h"

#include <string>
#include <vector>
#include <memory>
#include <variant>

namespace nsdk::transport_nimbus
{
    // =========================================================================
    // Math types for Pose (replacing AMD's Quaternion, Vector, NPose)
    // =========================================================================

    struct NQuaternion
    {
        float x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f;
    };

    struct NVector
    {
        float x = 0.0f, y = 0.0f, z = 0.0f;
    };

    struct NPose
    {
        NQuaternion orientation;
        NVector     position;
        NVector     orientationVelocity;
        NVector     positionVelocity;
        NVector     orientationAcceleration;
        NVector     positionAcceleration;
    };

    // Variant type for event values — alias to nsdk::NVariant for compatibility
    using NVariant = ::nsdk::NVariant;

    // =========================================================================
    // DeviceEvent — input device event message
    //
    // AMD: nsdk::transport_amd::DeviceEvent
    //   Contains inner classes Pose and DataElement.
    //   Batches multiple control events into a single message.
    // =========================================================================

    class DeviceEvent : public Message
    {
    public:
        // -----------------------------------------------------------------
        // Pose — orientation/position for VR/trackable devices
        //
        // AMD: nsdk::transport_amd::DeviceEvent::Pose (inherits NPose)
        // NimbusStream: standalone struct with frame index tracking
        // -----------------------------------------------------------------
        class Pose : public NPose
        {
        public:
            typedef std::shared_ptr<Pose> Ptr;

        public:
            Pose();
            Pose(const NQuaternion& orientation, const NVector& position, int64_t idx, int64_t baseIdx);
            Pose(const NQuaternion& orientation, const NVector& position,
                 const NVector& orientationVelocity, const NVector& positionVelocity,
                 int64_t idx, int64_t baseIdx);
            Pose(const NQuaternion& orientation, const NVector& position,
                 const NVector& orientationVelocity, const NVector& positionVelocity,
                 const NVector& orientationAcceleration, const NVector& positionAcceleration,
                 int64_t idx, int64_t baseIdx);
            Pose(const NPose& pose, int64_t idx, int64_t baseIdx);

            bool FromJSON(const nlohmann::json& elem);
            nlohmann::json ToJSON() const;

            inline int64_t GetFrameIdx() const noexcept { return m_Idx; }
            inline void SetFrameIdx(int64_t idx) noexcept { m_Idx = idx; }

            inline int64_t GetBaseFrameIdx() const noexcept { return m_BaseIdx; }
            inline void SetBaseFrameIdx(int64_t idx) noexcept { m_BaseIdx = idx; }

        protected:
            int64_t m_Idx = -1;
            int64_t m_BaseIdx = -1;
        };

        // -----------------------------------------------------------------
        // DataElement — typed data element with flags and timestamp
        //
        // AMD: nsdk::transport_amd::DeviceEvent::DataElement
        //   Wraps a JSON node with value, flags, and timestamp.
        //   Supports variant extraction (bool, int64, double, string).
        // -----------------------------------------------------------------
        class DataElement
        {
        public:
            typedef std::shared_ptr<DataElement> Ptr;

        public:
            DataElement(const nlohmann::json& elemNode);
            DataElement(const NVariant& value, uint64_t flags, npts timestamp);
            virtual ~DataElement();

            bool FromJSON(NVariant& value, uint64_t& flags, npts& timestamp) const;

            nlohmann::json ToJSON() const noexcept;

            bool GetTimestampValue(npts& value) const;
            bool GetFlagsValue(uint64_t& value) const;
            bool GetVariantValue(NVariant& val) const;

            std::string ToString() const;

        protected:
            nlohmann::json  m_ElemNode;
            NVariant        m_Value;
            uint64_t        m_Flags = 0;
            npts            m_Timestamp = -1;
        };

        // -----------------------------------------------------------------
        // DeviceEvent constructors and methods
        // -----------------------------------------------------------------

        DeviceEvent();
        DeviceEvent(transport_common::StreamID streamID);

        virtual bool FromJSON(const nlohmann::json& root) override;
        inline void Prepare() { m_Data += ToJSON(); }

        void AddElementValue(const std::string& id, const NVariant& value, uint64_t flags, npts timestamp);

        void AddValue(const std::string& id, const Pose& value, uint64_t flags, npts timestamp = -1LL);
        void AddValue(const std::string& id, const NVariant& value, uint64_t flags, npts timestamp = -1LL);

        void AddPoseValue(const std::string& id, const transport_common::Pose& pose, npts timestamp = -1LL);

        typedef std::vector<DataElement> Data;
        typedef std::pair<std::string, Data> DataPair;
        typedef std::vector<DataPair> DataCollection;

        inline const DataCollection& GetDataCollection() const { return m_Values; }
        inline transport_common::StreamID GetStreamID() const noexcept { return m_StreamID; }

    protected:
        std::string ToJSON() const;
        DataCollection m_Values;
        transport_common::StreamID m_StreamID = transport_common::DEFAULT_STREAM;
    };

    // =========================================================================
    // TrackableDeviceDisconnected — notification when a trackable device disconnects
    //
    // AMD: nsdk::transport_amd::TrackableDeviceDisconnected
    // =========================================================================

    class TrackableDeviceDisconnected : public Message
    {
    public:
        TrackableDeviceDisconnected();
        TrackableDeviceDisconnected(const std::string& id);

        virtual bool FromJSON(const nlohmann::json& root) override;
        std::string ToJSON() const;

        inline const std::string& GetID() const noexcept { return m_ID; }

    private:
        std::string m_ID;
    };

} // namespace nsdk::transport_nimbus

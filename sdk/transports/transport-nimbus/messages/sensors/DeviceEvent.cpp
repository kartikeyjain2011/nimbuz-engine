/*
 * NimbusStream SDK — Device Event Message
 * AMD ref: messages/sensors/DeviceEvent.cpp (364 lines)
 * Namespace: nsdk::transport_nimbus
 *
 * Input device event serialization: Pose (orientation/position/velocity/acceleration),
 * DataElement (timestamped value with flags), DeviceEvent (collection of named events),
 * TrackableDeviceDisconnected. JSON-based wire format.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "DeviceEvent.h"
#include "../../Channels.h"
#include "NLog.h"

#include <cstring>

namespace nsdk::transport_nimbus
{
    static constexpr const char* TAG_TIME        = "time";
    static constexpr const char* TAG_FLAGS       = "flags";
    static constexpr const char* TAG_ID          = "id";
    static constexpr const char* TAG_DATA        = "data";
    static constexpr const char* TAG_ORIENTATION = "orient";
    static constexpr const char* TAG_POSITION    = "pos";
    static constexpr const char* TAG_ORIENTATION_A = "orientA";
    static constexpr const char* TAG_POSITION_A    = "posA";
    static constexpr const char* TAG_ORIENTATION_V = "orientV";
    static constexpr const char* TAG_POSITION_V    = "posV";
    static constexpr const char* TAG_INDEX       = "frmIdx";
    static constexpr const char* TAG_BASE        = "baseFrmIdx";
    static constexpr const char* TAG_VALUE       = "val";
    static constexpr const char* TAG_EVENTS      = "events";
    static constexpr const char* TAG_STREAM_ID   = "StreamID";

    // ─────────────────────────────────────────────────────────────────────────
    // Pose — 6DoF orientation + position + velocities + accelerations
    // ─────────────────────────────────────────────────────────────────────────

    DeviceEvent::Pose::Pose() {}

    DeviceEvent::Pose::Pose(
        const NQuaternion& orient, const NVector& pos,
        int64_t idx, int64_t baseIdx)
        : m_Idx(idx), m_BaseIdx(baseIdx)
    {
        orientation = orient;
        position = pos;
    }

    DeviceEvent::Pose::Pose(
        const NQuaternion& orient, const NVector& pos,
        const NVector& orientVel, const NVector& posVel,
        int64_t idx, int64_t baseIdx)
        : m_Idx(idx), m_BaseIdx(baseIdx)
    {
        orientation = orient;
        position = pos;
        orientationVelocity = orientVel;
        positionVelocity = posVel;
    }

    DeviceEvent::Pose::Pose(
        const NQuaternion& orient, const NVector& pos,
        const NVector& orientVel, const NVector& posVel,
        const NVector& orientAccel, const NVector& posAccel,
        int64_t idx, int64_t baseIdx)
        : m_Idx(idx), m_BaseIdx(baseIdx)
    {
        orientation = orient;
        position = pos;
        orientationVelocity = orientVel;
        positionVelocity = posVel;
        orientationAcceleration = orientAccel;
        positionAcceleration = posAccel;
    }

    DeviceEvent::Pose::Pose(const NPose& pose, int64_t idx, int64_t baseIdx)
        : NPose(pose), m_Idx(idx), m_BaseIdx(baseIdx)
    {
    }

    bool DeviceEvent::Pose::FromJSON(const nlohmann::json& elem)
    {
        bool result = false;
        if (!elem.is_object())
            return false;

        if (elem.contains(TAG_INDEX))
        {
            m_Idx = elem[TAG_INDEX].get<int64_t>();
            result = true;
        }
        if (elem.contains(TAG_BASE))
        {
            m_BaseIdx = elem[TAG_BASE].get<int64_t>();
            result = true;
        }

        if (elem.contains(TAG_ORIENTATION))
        {
            auto& arr = elem[TAG_ORIENTATION];
            if (arr.is_array() && arr.size() >= 4)
            {
                orientation.x = arr[0].get<float>();
                orientation.y = arr[1].get<float>();
                orientation.z = arr[2].get<float>();
                orientation.w = arr[3].get<float>();
                result = true;
            }
        }
        if (elem.contains(TAG_POSITION))
        {
            auto& arr = elem[TAG_POSITION];
            if (arr.is_array() && arr.size() >= 3)
            {
                position.x = arr[0].get<float>();
                position.y = arr[1].get<float>();
                position.z = arr[2].get<float>();
                result = true;
            }
        }
        if (elem.contains(TAG_ORIENTATION_V))
        {
            auto& arr = elem[TAG_ORIENTATION_V];
            if (arr.is_array() && arr.size() >= 3)
            {
                orientationVelocity.x = arr[0].get<float>();
                orientationVelocity.y = arr[1].get<float>();
                orientationVelocity.z = arr[2].get<float>();
            }
        }
        if (elem.contains(TAG_POSITION_V))
        {
            auto& arr = elem[TAG_POSITION_V];
            if (arr.is_array() && arr.size() >= 3)
            {
                positionVelocity.x = arr[0].get<float>();
                positionVelocity.y = arr[1].get<float>();
                positionVelocity.z = arr[2].get<float>();
            }
        }
        if (elem.contains(TAG_ORIENTATION_A))
        {
            auto& arr = elem[TAG_ORIENTATION_A];
            if (arr.is_array() && arr.size() >= 3)
            {
                orientationAcceleration.x = arr[0].get<float>();
                orientationAcceleration.y = arr[1].get<float>();
                orientationAcceleration.z = arr[2].get<float>();
            }
        }
        if (elem.contains(TAG_POSITION_A))
        {
            auto& arr = elem[TAG_POSITION_A];
            if (arr.is_array() && arr.size() >= 3)
            {
                positionAcceleration.x = arr[0].get<float>();
                positionAcceleration.y = arr[1].get<float>();
                positionAcceleration.z = arr[2].get<float>();
            }
        }

        return result;
    }

    nlohmann::json DeviceEvent::Pose::ToJSON() const
    {
        nlohmann::json node = nlohmann::json::object();

        // Always write orientation and position (primary pose data)
        node[TAG_ORIENTATION] = { orientation.x, orientation.y, orientation.z, orientation.w };
        node[TAG_POSITION] = { position.x, position.y, position.z };

        // Write velocity/acceleration only if non-zero
        if (orientationVelocity.x != 0.0f || orientationVelocity.y != 0.0f || orientationVelocity.z != 0.0f)
            node[TAG_ORIENTATION_V] = { orientationVelocity.x, orientationVelocity.y, orientationVelocity.z };
        if (positionVelocity.x != 0.0f || positionVelocity.y != 0.0f || positionVelocity.z != 0.0f)
            node[TAG_POSITION_V] = { positionVelocity.x, positionVelocity.y, positionVelocity.z };
        if (orientationAcceleration.x != 0.0f || orientationAcceleration.y != 0.0f || orientationAcceleration.z != 0.0f)
            node[TAG_ORIENTATION_A] = { orientationAcceleration.x, orientationAcceleration.y, orientationAcceleration.z };
        if (positionAcceleration.x != 0.0f || positionAcceleration.y != 0.0f || positionAcceleration.z != 0.0f)
            node[TAG_POSITION_A] = { positionAcceleration.x, positionAcceleration.y, positionAcceleration.z };

        if (m_Idx != -1LL)
            node[TAG_INDEX] = m_Idx;
        if (m_BaseIdx != -1LL)
            node[TAG_BASE] = m_BaseIdx;

        return node;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // DataElement — timestamped value with flags
    // ─────────────────────────────────────────────────────────────────────────

    DeviceEvent::DataElement::DataElement(const nlohmann::json& elemNode)
        : m_ElemNode(elemNode)
    {
        if (m_ElemNode.contains(TAG_TIME))
            m_Timestamp = m_ElemNode[TAG_TIME].get<npts>();
        if (m_ElemNode.contains(TAG_FLAGS))
            m_Flags = m_ElemNode[TAG_FLAGS].get<uint64_t>();
        if (m_ElemNode.contains(TAG_VALUE))
        {
            auto& val = m_ElemNode[TAG_VALUE];
            if (val.is_boolean())
                m_Value = val.get<bool>();
            else if (val.is_number_integer())
                m_Value = val.get<int64_t>();
            else if (val.is_number_float())
                m_Value = val.get<double>();
            else if (val.is_string())
                m_Value = val.get<std::string>();
        }
    }

    DeviceEvent::DataElement::DataElement(
        const NVariant& value, uint64_t flags,
        npts timestamp)
        : m_Value(value)
        , m_Flags(flags)
        , m_Timestamp(timestamp)
    {
        m_ElemNode = nlohmann::json::object();
        if (timestamp != -1)
            m_ElemNode[TAG_TIME] = timestamp;
        if (flags != 0)
            m_ElemNode[TAG_FLAGS] = flags;

        std::visit([&](auto&& arg) {
            using T = std::decay_t<decltype(arg)>;
            if constexpr (std::is_same_v<T, bool> || std::is_same_v<T, int64_t> ||
                          std::is_same_v<T, double> || std::is_same_v<T, std::string>)
                m_ElemNode[TAG_VALUE] = arg;
            else if constexpr (std::is_same_v<T, ::nsdk::NFloat2D>)
                m_ElemNode[TAG_VALUE] = nlohmann::json::array({ arg.x, arg.y });
            else if constexpr (std::is_same_v<T, ::nsdk::NFloat3D>)
                m_ElemNode[TAG_VALUE] = nlohmann::json::array({ arg.x, arg.y, arg.z });
            // std::monostate — no value to serialize
        }, value);
    }

    DeviceEvent::DataElement::~DataElement() {}

    bool DeviceEvent::DataElement::FromJSON(
        NVariant& value, uint64_t& flags, npts& timestamp) const
    {
        flags = m_Flags;
        timestamp = m_Timestamp;
        value = m_Value;
        return m_ElemNode.contains(TAG_TIME);
    }

    nlohmann::json DeviceEvent::DataElement::ToJSON() const noexcept
    {
        return m_ElemNode;
    }

    bool DeviceEvent::DataElement::GetTimestampValue(npts& value) const
    {
        if (m_ElemNode.contains(TAG_TIME))
        {
            value = m_ElemNode[TAG_TIME].get<npts>();
            return true;
        }
        return false;
    }

    bool DeviceEvent::DataElement::GetFlagsValue(uint64_t& value) const
    {
        if (m_ElemNode.contains(TAG_FLAGS))
        {
            value = m_ElemNode[TAG_FLAGS].get<uint64_t>();
            return true;
        }
        return false;
    }

    bool DeviceEvent::DataElement::GetVariantValue(NVariant& val) const
    {
        if (!m_ElemNode.contains(TAG_VALUE))
            return false;

        auto& elem = m_ElemNode[TAG_VALUE];
        if (elem.is_boolean())
            val = elem.get<bool>();
        else if (elem.is_number_integer())
            val = elem.get<int64_t>();
        else if (elem.is_number_float())
            val = elem.get<double>();
        else if (elem.is_string())
            val = elem.get<std::string>();
        else
            return false;

        return true;
    }

    std::string DeviceEvent::DataElement::ToString() const
    {
        return m_ElemNode.dump();
    }

    // ─────────────────────────────────────────────────────────────────────────
    // DeviceEvent — collection of named device events
    // ─────────────────────────────────────────────────────────────────────────

    DeviceEvent::DeviceEvent()
        : Message(static_cast<uint8_t>(SENSOR_OP_CODE::DEVICE_EVENT))
    {
    }

    DeviceEvent::DeviceEvent(transport_common::StreamID streamID)
        : Message(static_cast<uint8_t>(SENSOR_OP_CODE::DEVICE_EVENT))
        , m_StreamID(streamID)
    {
    }

    std::string DeviceEvent::ToJSON() const
    {
        nlohmann::json root = nlohmann::json::object();
        nlohmann::json events = nlohmann::json::array();

        for (auto it = m_Values.begin(); it != m_Values.end(); ++it)
        {
            nlohmann::json eventNode = nlohmann::json::object();
            eventNode[TAG_ID] = it->first;

            nlohmann::json elements = nlohmann::json::array();
            const Data& data(it->second);
            for (auto dataIt = data.begin(); dataIt != data.end(); ++dataIt)
            {
                elements.push_back(dataIt->ToJSON());
            }

            eventNode[TAG_DATA] = elements;
            events.push_back(eventNode);
        }

        root[TAG_EVENTS] = events;

        if (m_StreamID != transport_common::DEFAULT_STREAM)
            root[TAG_STREAM_ID] = m_StreamID;

        return root.dump();
    }

    bool DeviceEvent::FromJSON(const nlohmann::json& root)
    {
        bool result = false;

        if (!root.contains(TAG_EVENTS) || !root[TAG_EVENTS].is_array())
            return false;

        auto& events = root[TAG_EVENTS];
        result = true;

        for (size_t i = 0; i < events.size(); i++)
        {
            auto& elem = events[i];
            if (!elem.is_object())
            {
                result = false;
                break;
            }

            if (!elem.contains(TAG_ID) || !elem.contains(TAG_DATA) ||
                !elem[TAG_DATA].is_array())
            {
                result = false;
                break;
            }

            const std::string& id = elem[TAG_ID].get_ref<const std::string&>();
            Data data;
            auto& dataArray = elem[TAG_DATA];
            for (size_t valIdx = 0; valIdx < dataArray.size(); valIdx++)
            {
                data.push_back(DataElement(dataArray[valIdx]));
            }
            m_Values.push_back(DataPair(id, data));
        }

        if (root.contains(TAG_STREAM_ID))
            m_StreamID = root[TAG_STREAM_ID].get<transport_common::StreamID>();
        else
            m_StreamID = transport_common::DEFAULT_STREAM;

        return result;
    }

    void DeviceEvent::AddElementValue(
        const std::string& id, const NVariant& value,
        uint64_t flags, npts timestamp)
    {
        DataCollection::iterator found;
        for (found = m_Values.begin(); found != m_Values.end(); ++found)
        {
            if (found->first == id)
                break;
        }
        if (found == m_Values.end())
        {
            m_Values.push_back(DataPair(id, Data()));
            found = m_Values.end() - 1;
        }
        found->second.push_back(DataElement(value, flags, timestamp));
    }

    void DeviceEvent::AddValue(
        const std::string& id, const Pose& value,
        uint64_t flags, npts timestamp)
    {
        // Serialize pose to JSON, then store as a variant-like element
        nlohmann::json poseJson = value.ToJSON();
        NVariant poseStr = poseJson.dump();
        AddElementValue(id, poseStr, flags, timestamp);
    }

    void DeviceEvent::AddValue(
        const std::string& id, const NVariant& value,
        uint64_t flags, npts timestamp)
    {
        AddElementValue(id, value, flags, timestamp);
    }

    void DeviceEvent::AddPoseValue(
        const std::string& id, const transport_common::Pose& pose, npts timestamp)
    {
        Pose p;
        if (pose.IsOrientation())
        {
            auto& o = pose.GetOrientation();
            p.orientation = { o.x, o.y, o.z, o.w };
        }
        if (pose.IsPosition())
        {
            auto& pos = pose.GetPosition();
            p.position = { pos.x, pos.y, pos.z };
        }
        if (pose.IsOrientationVelocity())
        {
            auto& v = pose.GetOrientationVelocity();
            p.orientationVelocity = { v.x, v.y, v.z };
        }
        if (pose.IsPositionVelocity())
        {
            auto& v = pose.GetPositionVelocity();
            p.positionVelocity = { v.x, v.y, v.z };
        }
        if (pose.IsOrientationAcceleration())
        {
            auto& a = pose.GetOrientationAcceleration();
            p.orientationAcceleration = { a.x, a.y, a.z };
        }
        if (pose.IsPositionAcceleration())
        {
            auto& a = pose.GetPositionAcceleration();
            p.positionAcceleration = { a.x, a.y, a.z };
        }
        AddValue(id, p, 0, timestamp);
    }

    // ─────────────────────────────────────────────────────────────────────────
    // TrackableDeviceDisconnected
    // ─────────────────────────────────────────────────────────────────────────

    TrackableDeviceDisconnected::TrackableDeviceDisconnected()
        : Message(static_cast<uint8_t>(SENSOR_OP_CODE::TRACKABLE_DEVICE_DISCONNECTED))
    {
    }

    TrackableDeviceDisconnected::TrackableDeviceDisconnected(const std::string& id)
        : Message(static_cast<uint8_t>(SENSOR_OP_CODE::TRACKABLE_DEVICE_DISCONNECTED))
        , m_ID(id)
    {
        m_Data += ToJSON();
    }

    bool TrackableDeviceDisconnected::FromJSON(const nlohmann::json& root)
    {
        if (!root.contains(TAG_ID))
            return false;
        m_ID = root[TAG_ID].get<std::string>();
        return true;
    }

    std::string TrackableDeviceDisconnected::ToJSON() const
    {
        nlohmann::json root = nlohmann::json::object();
        root[TAG_ID] = m_ID;
        return root.dump();
    }

} // namespace nsdk::transport_nimbus

/*
 * NimbusStream SDK — Trackable Device Capabilities Message
 * AMD ref: messages/sensors/TrackableDeviceCaps.cpp (205 lines)
 * Namespace: nsdk::transport_nimbus
 *
 * Device capability advertisement: device class (HMD, mouse, keyboard,
 * gamepad, touchscreen, VR controller), input/output control lists,
 * 6DoF flag, JSON serialization/deserialization.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "TrackableDeviceCaps.h"
#include "../../Channels.h"
#include "NLog.h"

#include <cstring>

namespace nsdk::transport_nimbus
{
    static constexpr const char* TAG_CLASS       = "class";
    static constexpr const char* TAG_CLASS_UNKNOWN         = "unknown";
    static constexpr const char* TAG_CLASS_HMD             = "hmd";
    static constexpr const char* TAG_CLASS_VR_CONTROLLER   = "ctrl";
    static constexpr const char* TAG_CLASS_GAME_CONTROLLER = "gctrl";
    static constexpr const char* TAG_CLASS_MOUSE           = "mouse";
    static constexpr const char* TAG_CLASS_TOUCHSCREEN     = "touchscreen";
    static constexpr const char* TAG_CLASS_KEYBOARD        = "kbd";
    static constexpr const char* TAG_ID          = "id";
    static constexpr const char* TAG_DESCRIPTION = "desc";
    static constexpr const char* TAG_INPUTS      = "inputs";
    static constexpr const char* TAG_OUTPUTS     = "outputs";
    static constexpr const char* TAG_DOF         = "DoF";

    // ─────────────────────────────────────────────────────────────────────────
    // Constructors
    // ─────────────────────────────────────────────────────────────────────────

    TrackableDeviceCaps::TrackableDeviceCaps()
        : Message(static_cast<uint8_t>(SENSOR_OP_CODE::TRACKABLE_DEVICE_CAPS))
        , m_Class(DeviceClass::UNKNOWN)
        , m_6DoF(true)
    {
    }

    TrackableDeviceCaps::TrackableDeviceCaps(
        const std::string& id, DeviceClass cls, const std::string& description,
        const std::vector<std::string>* const inputs,
        const std::vector<std::string>* const outputs, bool is6DoF)
        : Message(static_cast<uint8_t>(SENSOR_OP_CODE::TRACKABLE_DEVICE_CAPS))
        , m_ID(id)
        , m_Description(description)
        , m_Class(cls)
        , m_6DoF(is6DoF)
    {
        if (inputs != nullptr)
            m_Inputs = *inputs;
        if (outputs != nullptr)
            m_Outputs = *outputs;

        m_Data += ToJSON();
    }

    // ─────────────────────────────────────────────────────────────────────────
    // JSON Deserialization
    // ─────────────────────────────────────────────────────────────────────────

    bool TrackableDeviceCaps::FromJSON(const nlohmann::json& root)
    {
        if (!root.contains(TAG_ID) || !root[TAG_ID].is_string())
            return false;

        m_ID = root[TAG_ID].get<std::string>();

        if (root.contains(TAG_CLASS) && root[TAG_CLASS].is_string())
        {
            std::string cls = root[TAG_CLASS].get<std::string>();
            if (cls == TAG_CLASS_HMD)
                m_Class = DeviceClass::HMD;
            else if (cls == TAG_CLASS_VR_CONTROLLER)
                m_Class = DeviceClass::VR_CONTROLLER;
            else if (cls == TAG_CLASS_GAME_CONTROLLER)
                m_Class = DeviceClass::GAME_CONTROLLER;
            else if (cls == TAG_CLASS_MOUSE)
                m_Class = DeviceClass::MOUSE;
            else if (cls == TAG_CLASS_TOUCHSCREEN)
                m_Class = DeviceClass::TOUCHSCREEN;
            else if (cls == TAG_CLASS_KEYBOARD)
                m_Class = DeviceClass::KEYBOARD;
            else
                m_Class = DeviceClass::UNKNOWN;
        }

        if (root.contains(TAG_DESCRIPTION) && root[TAG_DESCRIPTION].is_string())
            m_Description = root[TAG_DESCRIPTION].get<std::string>();

        ParseControls(TAG_INPUTS, m_Inputs, root);
        ParseControls(TAG_OUTPUTS, m_Outputs, root);

        if (root.contains(TAG_DOF) && root[TAG_DOF].is_boolean())
            m_6DoF = root[TAG_DOF].get<bool>();

        return true;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // JSON Serialization
    // ─────────────────────────────────────────────────────────────────────────

    std::string TrackableDeviceCaps::ToJSON() const
    {
        nlohmann::json root = nlohmann::json::object();

        root[TAG_ID] = m_ID;

        switch (m_Class)
        {
        case DeviceClass::HMD:             root[TAG_CLASS] = TAG_CLASS_HMD;             break;
        case DeviceClass::VR_CONTROLLER:   root[TAG_CLASS] = TAG_CLASS_VR_CONTROLLER;   break;
        case DeviceClass::GAME_CONTROLLER: root[TAG_CLASS] = TAG_CLASS_GAME_CONTROLLER; break;
        case DeviceClass::MOUSE:           root[TAG_CLASS] = TAG_CLASS_MOUSE;           break;
        case DeviceClass::TOUCHSCREEN:     root[TAG_CLASS] = TAG_CLASS_TOUCHSCREEN;     break;
        case DeviceClass::KEYBOARD:        root[TAG_CLASS] = TAG_CLASS_KEYBOARD;        break;
        default:                           root[TAG_CLASS] = TAG_CLASS_UNKNOWN;          break;
        }

        if (!m_Description.empty())
            root[TAG_DESCRIPTION] = m_Description;

        nlohmann::json rootRef = root;
        CreateControls(TAG_INPUTS, m_Inputs, root);
        CreateControls(TAG_OUTPUTS, m_Outputs, root);
        root[TAG_DOF] = m_6DoF;

        return root.dump();
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Control list helpers
    // ─────────────────────────────────────────────────────────────────────────

    bool TrackableDeviceCaps::ParseControls(
        const char* tag, std::vector<std::string>& values,
        const nlohmann::json& root) const
    {
        values.clear();

        if (!root.contains(tag) || !root[tag].is_array())
            return true; // Not an error — controls are optional

        const auto& arr = root[tag];
        for (size_t i = 0; i < arr.size(); i++)
        {
            if (arr[i].is_string())
                values.push_back(arr[i].get<std::string>());
        }

        return true;
    }

    void TrackableDeviceCaps::CreateControls(
        const char* tag, const std::vector<std::string>& values,
        nlohmann::json& root) const
    {
        if (!values.empty())
        {
            nlohmann::json arr = nlohmann::json::array();
            for (const auto& val : values)
            {
                arr.push_back(val);
            }
            root[tag] = arr;
        }
    }

} // namespace nsdk::transport_nimbus

/*
 * NimbusStream SDK — Trackable Device Capabilities Message
 *
 * AMD reference: sdk/transports/transport-amd/messages/sensors/TrackableDeviceCaps.h (75 lines)
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * AMD's TrackableDeviceCaps.h defines:
 *   - TrackableDeviceCaps: device capability advertisement
 *     - DeviceClass enum: UNKNOWN, HMD, VR_CONTROLLER, MOUSE, TOUCHSCREEN, KEYBOARD, GAME_CONTROLLER
 *     - ID, class, description, inputs/outputs vectors, 6DoF flag
 *     - FromJSON/ToJSON serialization
 *     - ParseControls/CreateControls helpers for input/output lists
 *
 * NimbusStream changes:
 *   - JSONParser -> nlohmann::json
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

#include <string>
#include <vector>
#include <memory>

namespace nsdk::transport_nimbus
{
    class TrackableDeviceCaps : public Message
    {
    public:
        enum class DeviceClass
        {
            UNKNOWN,
            HMD,
            VR_CONTROLLER,
            MOUSE,
            TOUCHSCREEN,
            KEYBOARD,
            GAME_CONTROLLER,
        };

    public:
        TrackableDeviceCaps();
        TrackableDeviceCaps(const std::string& id, DeviceClass cls, const std::string& description,
            const std::vector<std::string>* const inputs = nullptr,
            const std::vector<std::string>* const outputs = nullptr, bool is6DoF = true);

        virtual bool FromJSON(const nlohmann::json& root) override;
        std::string ToJSON() const;

        inline const std::string& GetID() const noexcept { return m_ID; }
        inline DeviceClass GetClass() const noexcept { return m_Class; }
        inline const std::string& GetDescription() const noexcept { return m_Description; }

        inline const std::vector<std::string>& GetInputs() const noexcept { return m_Inputs; }
        inline const std::vector<std::string>& GetOutputs() const noexcept { return m_Outputs; }
        inline bool Is6DoF() const noexcept { return m_6DoF; }

    private:
        bool ParseControls(const char* tag, std::vector<std::string>& values, const nlohmann::json& root) const;
        void CreateControls(const char* tag, const std::vector<std::string>& values, nlohmann::json& root) const;

    protected:
        std::string m_ID;
        std::string m_Description;
        DeviceClass m_Class = DeviceClass::UNKNOWN;
        std::vector<std::string> m_Inputs, m_Outputs;
        bool m_6DoF = false;
    };

} // namespace nsdk::transport_nimbus

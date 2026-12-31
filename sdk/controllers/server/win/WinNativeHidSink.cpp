/*
 * NimbusStream SDK — Windows native HID UMDF report sink
 * Namespace: nsdk::ctls::svr
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#ifdef _WIN32

#include "WinNativeHidSink.h"

#include <cfgmgr32.h>
#include <hidsdi.h>
#include <setupapi.h>

#include <cstdio>
#include <iostream>
#include <vector>

#pragma comment(lib, "hid.lib")
#pragma comment(lib, "setupapi.lib")

namespace nsdk::ctls::svr
{
    namespace
    {
        constexpr wchar_t kNimbuzzSlotHardwareId[] = L"root\\NimbusGamepadUm";
        constexpr wchar_t kNimbuzzXboxHardwareId[] = L"root\\NimbusXboxUm";
        constexpr wchar_t kNimbuzzDualShock4HardwareId[] = L"root\\NimbusDualShock4Um";
        constexpr wchar_t kNimbuzzDualSenseHardwareId[] = L"root\\NimbusDualSenseUm";
        constexpr wchar_t kPlayerSlotValueName[] = L"PlayerSlot";
        constexpr wchar_t kHidProfileValueName[] = L"HidProfile";

        void CloseHandleIfOpen(HANDLE& handle) noexcept
        {
            if (handle != INVALID_HANDLE_VALUE)
            {
                CloseHandle(handle);
                handle = INVALID_HANDLE_VALUE;
            }
        }

        bool MultiSzContains(
            const std::vector<wchar_t>& values,
            const wchar_t* expected) noexcept
        {
            if (!expected)
                return false;
            const wchar_t* item = values.data();
            const wchar_t* const end = values.data() + values.size();
            while (item < end && *item != L'\0')
            {
                if (_wcsicmp(item, expected) == 0)
                    return true;
                const size_t length = wcslen(item);
                if (length >= static_cast<size_t>(end - item))
                    break;
                item += length + 1;
            }
            return false;
        }

        bool ReadHardwareIds(
            HDEVINFO deviceInfo,
            PSP_DEVINFO_DATA deviceData,
            std::vector<wchar_t>* hardwareIds) noexcept
        {
            if (!deviceInfo || deviceInfo == INVALID_HANDLE_VALUE ||
                !deviceData || !hardwareIds)
            {
                return false;
            }

            DWORD type = 0;
            DWORD required = 0;
            (void)SetupDiGetDeviceRegistryPropertyW(
                deviceInfo, deviceData, SPDRP_HARDWAREID, &type,
                nullptr, 0, &required);
            if (required == 0 || GetLastError() != ERROR_INSUFFICIENT_BUFFER)
                return false;

            hardwareIds->assign((required / sizeof(wchar_t)) + 1, L'\0');
            if (!SetupDiGetDeviceRegistryPropertyW(
                    deviceInfo, deviceData, SPDRP_HARDWAREID, &type,
                    reinterpret_cast<PBYTE>(hardwareIds->data()),
                    required, &required) ||
                type != REG_MULTI_SZ)
            {
                hardwareIds->clear();
                return false;
            }
            return true;
        }

        bool IsNimbuzzRootDevice(
            HDEVINFO deviceInfo,
            PSP_DEVINFO_DATA deviceData) noexcept
        {
            std::vector<wchar_t> ids;
            if (!ReadHardwareIds(deviceInfo, deviceData, &ids))
                return false;
            return MultiSzContains(ids, kNimbuzzSlotHardwareId) ||
                   MultiSzContains(ids, kNimbuzzXboxHardwareId) ||
                   MultiSzContains(ids, kNimbuzzDualShock4HardwareId) ||
                   MultiSzContains(ids, kNimbuzzDualSenseHardwareId);
        }

        bool ReadDeviceSlot(
            HDEVINFO deviceInfo,
            PSP_DEVINFO_DATA deviceData,
            DWORD* slot) noexcept
        {
            if (!slot)
                return false;
            *slot = 0;
            HKEY key = SetupDiOpenDevRegKey(
                deviceInfo, deviceData, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
            if (key == INVALID_HANDLE_VALUE)
                return false;

            DWORD type = 0;
            DWORD value = 0;
            DWORD size = sizeof(value);
            const LSTATUS result = RegQueryValueExW(
                key, kPlayerSlotValueName, nullptr, &type,
                reinterpret_cast<LPBYTE>(&value), &size);
            RegCloseKey(key);
            if (result != ERROR_SUCCESS || type != REG_DWORD || size != sizeof(value))
                return false;

            *slot = value;
            return true;
        }

        bool SetDeviceProfileByInstance(
            const std::wstring& instanceId,
            DWORD profile) noexcept
        {
            if (instanceId.empty())
                return false;
            const std::wstring path =
                L"SYSTEM\\CurrentControlSet\\Enum\\" + instanceId +
                L"\\Device Parameters";
            HKEY key = nullptr;
            if (RegOpenKeyExW(
                    HKEY_LOCAL_MACHINE, path.c_str(), 0, KEY_SET_VALUE, &key) !=
                ERROR_SUCCESS)
            {
                return false;
            }
            const LSTATUS result = RegSetValueExW(
                key, kHidProfileValueName, 0, REG_DWORD,
                reinterpret_cast<const BYTE*>(&profile), sizeof(profile));
            RegCloseKey(key);
            return result == ERROR_SUCCESS;
        }

        bool ReadDeviceInstanceId(
            HDEVINFO deviceInfo,
            PSP_DEVINFO_DATA deviceData,
            std::wstring* instanceId) noexcept
        {
            if (!instanceId)
                return false;
            DWORD required = 0;
            (void)SetupDiGetDeviceInstanceIdW(
                deviceInfo, deviceData, nullptr, 0, &required);
            if (required == 0 || GetLastError() != ERROR_INSUFFICIENT_BUFFER)
                return false;
            std::vector<wchar_t> value(required, L'\0');
            if (!SetupDiGetDeviceInstanceIdW(
                    deviceInfo, deviceData, value.data(), required, &required))
            {
                return false;
            }
            *instanceId = value.data();
            return !instanceId->empty();
        }

        bool FindNimbuzzSlotDevice(
            uint8_t slot,
            std::wstring* instanceId) noexcept
        {
            HDEVINFO deviceInfo = SetupDiGetClassDevsW(
                nullptr, nullptr, nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
            if (deviceInfo == INVALID_HANDLE_VALUE)
                return false;

            bool found = false;
            for (DWORD index = 0; ; ++index)
            {
                SP_DEVINFO_DATA data{};
                data.cbSize = sizeof(data);
                if (!SetupDiEnumDeviceInfo(deviceInfo, index, &data))
                    break;

                std::vector<wchar_t> ids;
                DWORD deviceSlot = 0;
                if (!ReadHardwareIds(deviceInfo, &data, &ids) ||
                    !MultiSzContains(ids, kNimbuzzSlotHardwareId) ||
                    !ReadDeviceSlot(deviceInfo, &data, &deviceSlot) ||
                    deviceSlot != slot)
                {
                    continue;
                }

                found = ReadDeviceInstanceId(deviceInfo, &data, instanceId);
                break;
            }
            SetupDiDestroyDeviceInfoList(deviceInfo);
            return found;
        }

        std::vector<std::wstring> FindAllNimbuzzRootDevices()
        {
            std::vector<std::wstring> instances;
            HDEVINFO deviceInfo = SetupDiGetClassDevsW(
                nullptr, nullptr, nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
            if (deviceInfo == INVALID_HANDLE_VALUE)
                return instances;

            for (DWORD index = 0; ; ++index)
            {
                SP_DEVINFO_DATA data{};
                data.cbSize = sizeof(data);
                if (!SetupDiEnumDeviceInfo(deviceInfo, index, &data))
                    break;
                if (!IsNimbuzzRootDevice(deviceInfo, &data))
                    continue;
                std::wstring instanceId;
                if (ReadDeviceInstanceId(deviceInfo, &data, &instanceId))
                    instances.push_back(std::move(instanceId));
            }
            SetupDiDestroyDeviceInfoList(deviceInfo);
            return instances;
        }

        bool ProfileRegistryValue(
            ControllerTargetProfile profile,
            DWORD* value) noexcept
        {
            if (!value)
                return false;
            switch (profile)
            {
            case ControllerTargetProfile::DUALSENSE:
                *value = 1;
                return true;
            case ControllerTargetProfile::DUALSHOCK4:
                *value = 2;
                return true;
            case ControllerTargetProfile::XBOX360:
                *value = 3;
                return true;
            default:
                return false;
            }
        }

        std::wstring ReadSerial(HANDLE device)
        {
            wchar_t serial[128] = {};
            if (!HidD_GetSerialNumberString(device, serial, sizeof(serial)))
                return {};
            return serial;
        }

        bool HasDeviceProblem(const std::wstring& instanceId) noexcept
        {
            DEVINST devInst = 0;
            ULONG status = 0;
            ULONG problem = 0;
            return CM_Locate_DevNodeW(
                       &devInst,
                       const_cast<DEVINSTID_W>(instanceId.c_str()),
                       CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS &&
                   CM_Get_DevNode_Status(&status, &problem, devInst, 0) ==
                       CR_SUCCESS &&
                   (status & DN_HAS_PROBLEM) != 0;
        }

        bool IsControlCollection(HANDLE device, size_t minOutputBytes)
        {
            PHIDP_PREPARSED_DATA preparsed = nullptr;
            if (!HidD_GetPreparsedData(device, &preparsed) || !preparsed)
                return false;
            HIDP_CAPS caps{};
            const auto status = HidP_GetCaps(preparsed, &caps);
            HidD_FreePreparsedData(preparsed);
            if (status != HIDP_STATUS_SUCCESS)
                return false;
            return caps.OutputReportByteLength >= minOutputBytes;
        }
    }

    WinNativeHidSink::WinNativeHidSink()
    {
        m_handles.fill(INVALID_HANDLE_VALUE);
        // A prior service crash can leave a UMDF root device enabled. No lease
        // survives a server restart, so hide every Nimbus-owned slot device
        // before accepting a new attachment.
        DisableAllNimbuzzSlotDevices();

        // Learn now whether the installed driver has the controller profiles,
        // so that no player waits for the answer during an attachment.
        if (OpenGamepadSlot(ControllerTargetProfile::DUALSENSE, 0))
            CloseGamepadSlot(ControllerTargetProfile::DUALSENSE, 0);
    }

    WinNativeHidSink::~WinNativeHidSink()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (HANDLE& handle : m_handles)
            CloseHandleIfOpen(handle);
        for (std::wstring& instanceId : m_activeDeviceInstances)
        {
            if (!instanceId.empty())
                (void)DisableDeviceInstance(instanceId);
            instanceId.clear();
        }
    }

    size_t WinNativeHidSink::FamilyIndex(ControllerTargetProfile profile) noexcept
    {
        switch (profile)
        {
        case ControllerTargetProfile::XBOX360:
            return 0;
        case ControllerTargetProfile::DUALSHOCK4:
            return 1;
        case ControllerTargetProfile::DUALSENSE:
            return 2;
        default:
            return kFamilyCount;
        }
    }

    size_t WinNativeHidSink::HandleIndex(
        ControllerTargetProfile profile,
        uint8_t slot) noexcept
    {
        const size_t family = FamilyIndex(profile);
        if (family >= kFamilyCount || slot >= MAX_GAMEPAD_SLOTS)
            return kFamilyCount * MAX_GAMEPAD_SLOTS;
        return family * MAX_GAMEPAD_SLOTS + slot;
    }

    std::wstring WinNativeHidSink::ExpectedSerial(
        ControllerTargetProfile profile,
        uint8_t slot)
    {
        const wchar_t* prefix = L"NIMBUZZ-GAMEPAD-";
        switch (profile)
        {
        case ControllerTargetProfile::XBOX360:
            prefix = L"NIMBUZZ-XBOX-";
            break;
        case ControllerTargetProfile::DUALSHOCK4:
            prefix = L"NIMBUZZ-DS4-";
            break;
        case ControllerTargetProfile::DUALSENSE:
            prefix = L"NIMBUZZ-DUALSENSE-";
            break;
        default:
            break;
        }
        wchar_t serial[32] = {};
        swprintf_s(serial, L"%s%u", prefix, static_cast<unsigned>(slot));
        return serial;
    }

    size_t WinNativeHidSink::ExpectedReportSize(
        ControllerTargetProfile profile) noexcept
    {
        return profile == ControllerTargetProfile::XBOX360
            ? NIMBUZZ_GENERIC_HID_REPORT_SIZE
            : NIMBUZZ_DUALSENSE_REPORT_SIZE;
    }

    uint8_t WinNativeHidSink::ControlReportId(
        ControllerTargetProfile profile) noexcept
    {
        return profile == ControllerTargetProfile::XBOX360
            ? NIMBUZZ_GENERIC_HID_CONTROL_REPORT_ID
            : NIMBUZZ_DUALSENSE_CONTROL_REPORT_ID;
    }

    bool WinNativeHidSink::ConfigureAndEnableSlotDevice(
        ControllerTargetProfile profile,
        uint8_t slot,
        std::wstring* instanceId) noexcept
    {
        if (!instanceId || slot >= MAX_GAMEPAD_SLOTS)
            return false;

        DWORD profileValue = 0;
        if (!ProfileRegistryValue(profile, &profileValue))
            return false;

        std::wstring foundInstance;
        if (!FindNimbuzzSlotDevice(slot, &foundInstance))
            return false;

        // Reconfigure only while disabled: VID/PID, serial, report descriptor,
        // and control collection are chosen by the UMDF driver at start.
        if (!DisableDeviceInstance(foundInstance) ||
            !SetDeviceProfileByInstance(foundInstance, profileValue))
        {
            return false;
        }
        Sleep(50);

        DEVINST devInst = 0;
        CONFIGRET result = CM_Locate_DevNodeW(
            &devInst,
            const_cast<DEVINSTID_W>(foundInstance.c_str()),
            CM_LOCATE_DEVNODE_NORMAL);
        if (result != CR_SUCCESS)
            return false;

        result = CM_Enable_DevNode(devInst, 0);
        if (result != CR_SUCCESS)
            return false;

        *instanceId = std::move(foundInstance);
        return true;
    }

    bool WinNativeHidSink::DisableDeviceInstance(
        const std::wstring& instanceId) noexcept
    {
        if (instanceId.empty())
            return false;

        DEVINST devInst = 0;
        const CONFIGRET locate = CM_Locate_DevNodeW(
            &devInst,
            const_cast<DEVINSTID_W>(instanceId.c_str()),
            CM_LOCATE_DEVNODE_NORMAL);
        if (locate != CR_SUCCESS)
            return false;

        return CM_Disable_DevNode(devInst, CM_DISABLE_UI_NOT_OK) == CR_SUCCESS;
    }

    void WinNativeHidSink::DisableAllNimbuzzSlotDevices() noexcept
    {
        try
        {
            for (const std::wstring& instanceId : FindAllNimbuzzRootDevices())
                (void)DisableDeviceInstance(instanceId);
        }
        catch (...)
        {
            // Startup cleanup is best-effort. A later attachment still fails
            // closed when it cannot activate exactly its requested slot.
        }
    }

    HANDLE WinNativeHidSink::OpenControlCollection(
        ControllerTargetProfile profile,
        uint8_t slot,
        bool* startedAsGeneric) noexcept
    {
        const std::wstring expected = ExpectedSerial(profile, slot);
        const std::wstring generic =
            ExpectedSerial(ControllerTargetProfile::GENERIC_HID, slot);
        const size_t minOutput = ExpectedReportSize(profile);
        GUID hidGuid{};
        HidD_GetHidGuid(&hidGuid);
        HDEVINFO deviceInfo = SetupDiGetClassDevsW(
            &hidGuid, nullptr, nullptr,
            DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
        if (deviceInfo == INVALID_HANDLE_VALUE)
            return INVALID_HANDLE_VALUE;

        HANDLE found = INVALID_HANDLE_VALUE;
        SP_DEVICE_INTERFACE_DATA interfaceData{};
        interfaceData.cbSize = sizeof(interfaceData);
        for (DWORD index = 0;
             SetupDiEnumDeviceInterfaces(
                 deviceInfo, nullptr, &hidGuid, index, &interfaceData);
             ++index)
        {
            DWORD required = 0;
            SetupDiGetDeviceInterfaceDetailW(
                deviceInfo, &interfaceData, nullptr, 0, &required, nullptr);
            if (required == 0)
                continue;
            std::vector<uint8_t> buffer(required);
            auto* detail =
                reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buffer.data());
            detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
            if (!SetupDiGetDeviceInterfaceDetailW(
                    deviceInfo, &interfaceData, detail, required, nullptr, nullptr))
            {
                continue;
            }

            HANDLE candidate = CreateFileW(
                detail->DevicePath,
                GENERIC_READ | GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE,
                nullptr,
                OPEN_EXISTING,
                0,
                nullptr);
            if (candidate == INVALID_HANDLE_VALUE)
                continue;
            const std::wstring serial = ReadSerial(candidate);
            if (serial == expected && IsControlCollection(candidate, minOutput))
            {
                found = candidate;
                break;
            }
            if (serial == generic)
                *startedAsGeneric = true;
            CloseHandle(candidate);
        }

        SetupDiDestroyDeviceInfoList(deviceInfo);
        return found;
    }

    bool WinNativeHidSink::OpenGamepadSlot(
        ControllerTargetProfile profile,
        uint8_t slot) noexcept
    {
        const size_t index = HandleIndex(profile, slot);
        if (index >= m_handles.size())
            return false;
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_handles[index] != INVALID_HANDLE_VALUE)
            return true;
        if (m_driverIsGenericOnly)
            return false;

        // The lease manager permits one target per slot. Defend that invariant
        // at the device boundary too so a failed/abandoned earlier target cannot
        // leave another branded device visible for the same player.
        if (!m_activeDeviceInstances[slot].empty())
        {
            (void)DisableDeviceInstance(m_activeDeviceInstances[slot]);
            m_activeDeviceInstances[slot].clear();
        }

        std::wstring instanceId;
        if (!ConfigureAndEnableSlotDevice(profile, slot, &instanceId))
        {
            std::cerr << "[WinNativeHidSink] no provisioned UMDF slot "
                      << static_cast<int>(slot) << " for profile "
                      << static_cast<int>(profile) << "\n";
            return false;
        }

        HANDLE handle = INVALID_HANDLE_VALUE;
        // PnP publishes the vendor control collection asynchronously after
        // CM_Enable_DevNode. Wait only here, before acknowledging attachment.
        for (unsigned attempt = 0; attempt < 30; ++attempt)
        {
            handle = OpenControlCollection(
                profile, slot, &m_driverIsGenericOnly);
            // A driver older than HidProfile starts as the generic pad whatever
            // was requested, and a device with a problem never starts. Waiting
            // on would hold every other input of the player for nothing.
            if (handle != INVALID_HANDLE_VALUE || m_driverIsGenericOnly ||
                HasDeviceProblem(instanceId))
                break;
            Sleep(100);
        }
        if (handle == INVALID_HANDLE_VALUE)
        {
            if (m_driverIsGenericOnly)
                std::cerr << "[WinNativeHidSink] the installed UMDF driver has no "
                             "controller profiles, using ViGEm only\n";
            std::cerr << "[WinNativeHidSink] no UMDF control collection for profile "
                      << static_cast<int>(profile)
                      << " slot " << static_cast<int>(slot) << "\n";
            (void)DisableDeviceInstance(instanceId);
            return false;
        }
        m_handles[index] = handle;
        m_activeDeviceInstances[slot] = std::move(instanceId);
        return true;
    }

    void WinNativeHidSink::CloseGamepadSlot(
        ControllerTargetProfile profile,
        uint8_t slot) noexcept
    {
        const size_t index = HandleIndex(profile, slot);
        if (index >= m_handles.size())
            return;
        std::lock_guard<std::mutex> lock(m_mutex);
        CloseHandleIfOpen(m_handles[index]);
        if (!m_activeDeviceInstances[slot].empty())
        {
            if (!DisableDeviceInstance(m_activeDeviceInstances[slot]))
            {
                std::cerr << "[WinNativeHidSink] failed to hide UMDF slot "
                          << static_cast<int>(slot) << " after lease release\n";
            }
            m_activeDeviceInstances[slot].clear();
        }
    }

    bool WinNativeHidSink::SubmitStateReport(
        ControllerTargetProfile profile,
        uint8_t slot,
        const uint8_t* report,
        size_t size) noexcept
    {
        const size_t index = HandleIndex(profile, slot);
        const size_t expected = ExpectedReportSize(profile);
        if (index >= m_handles.size() || !report || size != expected)
            return false;
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_handles[index] == INVALID_HANDLE_VALUE)
            return false;
        std::vector<uint8_t> control(report, report + size);
        control[0] = ControlReportId(profile);
        return HidD_SetOutputReport(
                   m_handles[index],
                   control.data(),
                   static_cast<ULONG>(control.size())) == TRUE;
    }

} // namespace nsdk::ctls::svr

#endif

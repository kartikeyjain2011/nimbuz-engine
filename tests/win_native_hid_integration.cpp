/*
 * Native Windows HID slot lifecycle integration test.
 *
 * Runs as LocalSystem on a provisioned guest. It exercises the same
 * WinNativeHidSink and NimbuzzNativeHidTargetFactory used by WebRTC:
 * enable the dormant slot -> assign source-matched identity -> inject a
 * report -> read it from the HID gamepad collection -> neutralize/disable.
 */

#ifdef _WIN32

#include "../sdk/controllers/server/NimbuzzNativeHid.h"
#include "../sdk/controllers/server/win/WinNativeHidSink.h"

#include <hidsdi.h>
#include <setupapi.h>

#include <array>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#pragma comment(lib, "hid.lib")
#pragma comment(lib, "setupapi.lib")

namespace
{
    constexpr uint32_t SEM_A = 0x1000;

    struct HidInterface
    {
        HANDLE handle = INVALID_HANDLE_VALUE;
        uint16_t vendorId = 0;
        uint16_t productId = 0;
        uint16_t inputBytes = 0;
        uint16_t outputBytes = 0;
    };

    void Close(HANDLE& handle) noexcept
    {
        if (handle != INVALID_HANDLE_VALUE)
        {
            CloseHandle(handle);
            handle = INVALID_HANDLE_VALUE;
        }
    }

    std::wstring ExpectedSerial(
        nsdk::ctls::ControllerTargetProfile profile,
        uint8_t slot)
    {
        const wchar_t* prefix = L"NIMBUZZ-";
        switch (profile)
        {
        case nsdk::ctls::ControllerTargetProfile::XBOX360:
            prefix = L"NIMBUZZ-XBOX-";
            break;
        case nsdk::ctls::ControllerTargetProfile::DUALSHOCK4:
            prefix = L"NIMBUZZ-DS4-";
            break;
        case nsdk::ctls::ControllerTargetProfile::DUALSENSE:
            prefix = L"NIMBUZZ-DUALSENSE-";
            break;
        default:
            break;
        }
        wchar_t value[32] = {};
        swprintf_s(value, L"%s%u", prefix, static_cast<unsigned>(slot));
        return value;
    }

    bool QueryCaps(
        HANDLE handle,
        uint16_t* inputBytes,
        uint16_t* outputBytes)
    {
        PHIDP_PREPARSED_DATA preparsed = nullptr;
        if (!HidD_GetPreparsedData(handle, &preparsed) || !preparsed)
            return false;
        HIDP_CAPS caps{};
        const NTSTATUS status = HidP_GetCaps(preparsed, &caps);
        HidD_FreePreparsedData(preparsed);
        if (status != HIDP_STATUS_SUCCESS)
            return false;
        *inputBytes = caps.InputReportByteLength;
        *outputBytes = caps.OutputReportByteLength;
        return true;
    }

    HidInterface OpenInputCollection(
        const std::wstring& expectedSerial,
        uint16_t expectedVendor,
        uint16_t expectedProduct,
        uint16_t minimumInputBytes)
    {
        GUID hidGuid{};
        HidD_GetHidGuid(&hidGuid);
        HDEVINFO deviceInfo = SetupDiGetClassDevsW(
            &hidGuid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
        if (deviceInfo == INVALID_HANDLE_VALUE)
            return {};

        HidInterface found;
        SP_DEVICE_INTERFACE_DATA interfaceData{};
        interfaceData.cbSize = sizeof(interfaceData);
        for (DWORD index = 0;
             SetupDiEnumDeviceInterfaces(
                 deviceInfo, nullptr, &hidGuid, index, &interfaceData);
             ++index)
        {
            DWORD required = 0;
            (void)SetupDiGetDeviceInterfaceDetailW(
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
                GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE,
                nullptr,
                OPEN_EXISTING,
                0,
                nullptr);
            if (candidate == INVALID_HANDLE_VALUE)
                continue;

            wchar_t serial[128] = {};
            HIDD_ATTRIBUTES attributes{};
            attributes.Size = sizeof(attributes);
            uint16_t inputBytes = 0;
            uint16_t outputBytes = 0;
            const bool isMatch =
                HidD_GetSerialNumberString(candidate, serial, sizeof(serial)) &&
                expectedSerial == serial &&
                HidD_GetAttributes(candidate, &attributes) &&
                attributes.VendorID == expectedVendor &&
                attributes.ProductID == expectedProduct &&
                QueryCaps(candidate, &inputBytes, &outputBytes) &&
                inputBytes >= minimumInputBytes &&
                outputBytes == 0;
            if (isMatch)
            {
                found.handle = candidate;
                found.vendorId = attributes.VendorID;
                found.productId = attributes.ProductID;
                found.inputBytes = inputBytes;
                found.outputBytes = outputBytes;
                break;
            }
            Close(candidate);
        }

        SetupDiDestroyDeviceInfoList(deviceInfo);
        return found;
    }

    bool WaitForInputCollection(
        const std::wstring& serial,
        uint16_t vendor,
        uint16_t product,
        uint16_t bytes,
        HidInterface* result)
    {
        if (!result)
            return false;
        for (unsigned attempt = 0; attempt < 30; ++attempt)
        {
            HidInterface candidate =
                OpenInputCollection(serial, vendor, product, bytes);
            if (candidate.handle != INVALID_HANDLE_VALUE)
            {
                *result = candidate;
                return true;
            }
            Sleep(100);
        }
        return false;
    }

    bool WaitForInputCollectionGone(
        const std::wstring& serial,
        uint16_t vendor,
        uint16_t product,
        uint16_t bytes)
    {
        for (unsigned attempt = 0; attempt < 30; ++attempt)
        {
            HidInterface candidate =
                OpenInputCollection(serial, vendor, product, bytes);
            if (candidate.handle == INVALID_HANDLE_VALUE)
                return true;
            Close(candidate.handle);
            Sleep(100);
        }
        return false;
    }

    bool Check(
        bool condition,
        const char* expression,
        int line)
    {
        if (!condition)
        {
            std::cerr << "CHECK failed at line " << line << ": "
                      << expression << "\n";
            return false;
        }
        return true;
    }

#define CHECK(expression) \
    do { if (!Check((expression), #expression, __LINE__)) return false; } while (false)

    bool Exercise(
        nsdk::ctls::svr::NimbuzzNativeHidTargetFactory& factory,
        nsdk::ctls::ControllerTargetProfile profile,
        uint8_t slot,
        uint16_t vendor,
        uint16_t product,
        uint16_t reportBytes)
    {
        const std::wstring serial = ExpectedSerial(profile, slot);
        auto target = factory.Create(profile, static_cast<int8_t>(slot));
        CHECK(target != nullptr);
        CHECK(target->IsReady());
        CHECK(target->GetProfile() == profile);

        nsdk::ctls::svr::VirtualControllerState state;
        state.leftX = 1.0f;
        state.buttons = SEM_A;
        target->ApplyState(state);

        HidInterface input;
        CHECK(WaitForInputCollection(serial, vendor, product, reportBytes, &input));
        std::vector<uint8_t> report(reportBytes, 0);
        report[0] = 0x01;
        CHECK(HidD_GetInputReport(
            input.handle, report.data(), static_cast<ULONG>(report.size())) == TRUE);
        Close(input.handle);

        CHECK(report[0] == 0x01);
        if (profile == nsdk::ctls::ControllerTargetProfile::XBOX360)
        {
            CHECK(report[1] & 0x01); // generic HID button 1 = south/A
            CHECK(report[4] == 0xff && report[5] == 0x7f);
        }
        else if (profile == nsdk::ctls::ControllerTargetProfile::DUALSHOCK4)
        {
            CHECK(report[1] == 0xff);
            CHECK(report[5] & 0x20); // Cross
        }
        else
        {
            CHECK(report[1] == 0xff);
            CHECK(report[8] & 0x20); // Cross
        }

        target.reset(); // neutral report, then CM_Disable_DevNode
        CHECK(WaitForInputCollectionGone(serial, vendor, product, reportBytes));
        return true;
    }
}

int main()
{
    using nsdk::ctls::ControllerTargetProfile;
    using namespace nsdk::ctls::svr;

    WinNativeHidSink sink;
    NimbuzzNativeHidTargetFactory::SetReportSink(&sink);
    NimbuzzNativeHidTargetFactory playStationFactory(
        NimbuzzNativeHidTargetFactory::Scope::PlayStation);
    NimbuzzNativeHidTargetFactory xboxFactory(
        NimbuzzNativeHidTargetFactory::Scope::Xbox);

    bool passed = true;
    for (uint8_t slot = 0; slot < MAX_GAMEPAD_SLOTS && passed; ++slot)
    {
        passed = Exercise(xboxFactory, ControllerTargetProfile::XBOX360, slot,
                          NIMBUZZ_XBOX_HID_GUEST_VID,
                          NIMBUZZ_XBOX_HID_GUEST_PID, 16) &&
                 Exercise(playStationFactory, ControllerTargetProfile::DUALSHOCK4, slot,
                          NIMBUZZ_DS4_HID_GUEST_VID,
                          NIMBUZZ_DS4_HID_GUEST_PID, 64) &&
                 Exercise(playStationFactory, ControllerTargetProfile::DUALSENSE, slot,
                          NIMBUZZ_DUALSENSE_GUEST_VID,
                          NIMBUZZ_DUALSENSE_GUEST_PID, 64);
    }

    NimbuzzNativeHidTargetFactory::SetReportSink(nullptr);
    if (passed)
        std::cout << "native HID slot integration passed\n";
    return passed ? 0 : 1;
}

#endif

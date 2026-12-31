#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "../DualSenseCapture.h"
#include "../../../common/NimbusLog.h"

#include <windows.h>
#include <hidsdi.h>
#include <hidpi.h>
#include <setupapi.h>

#include <algorithm>
#include <cctype>
#include <cstring>

#ifdef _MSC_VER
#pragma comment(lib, "hid.lib")
#pragma comment(lib, "setupapi.lib")
#endif

namespace nimbus::controller
{
    namespace
    {
        constexpr USAGE kUsagePageGenericDesktop = 0x01;
        constexpr USAGE kUsageGamepad = 0x05;
        constexpr USAGE kUsageJoystick = 0x04;

        std::string Narrow(const wchar_t* wide) noexcept
        {
            if (!wide)
                return {};
            const int needed = WideCharToMultiByte(
                CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
            if (needed <= 1)
                return {};
            std::string out(static_cast<size_t>(needed - 1), '\0');
            WideCharToMultiByte(
                CP_UTF8, 0, wide, -1, out.data(), needed, nullptr, nullptr);
            return out;
        }

        DualSenseTransport DetectTransport(const std::string& path) noexcept
        {
            std::string upper = path;
            std::transform(upper.begin(), upper.end(), upper.begin(),
                [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
            // Bluetooth HID class GUID {00001124-0000-1000-8000-00805F9B34FB}
            // appears in the device path even when BTHENUM is absent.
            if (upper.find("BTHENUM") != std::string::npos ||
                upper.find("BTHLEDEVICE") != std::string::npos ||
                upper.find("00001124-0000-1000-8000-00805F9B34FB") != std::string::npos)
            {
                return DualSenseTransport::Bluetooth;
            }
            return DualSenseTransport::Usb;
        }

        HANDLE OpenDevice(const std::string& path, bool overlapped)
        {
            const int needed = MultiByteToWideChar(
                CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
            if (needed <= 1)
                return INVALID_HANDLE_VALUE;
            std::wstring wide(static_cast<size_t>(needed), L'\0');
            MultiByteToWideChar(
                CP_UTF8, 0, path.c_str(), -1, wide.data(), needed);
            DWORD flags = FILE_ATTRIBUTE_NORMAL;
            if (overlapped)
                flags |= FILE_FLAG_OVERLAPPED;
            HANDLE handle = CreateFileW(
                wide.c_str(),
                GENERIC_READ | GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE,
                nullptr,
                OPEN_EXISTING,
                flags,
                nullptr);
            if (handle != INVALID_HANDLE_VALUE)
                return handle;
            return CreateFileW(
                wide.c_str(),
                GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE,
                nullptr,
                OPEN_EXISTING,
                flags,
                nullptr);
        }

        bool ReadCaps(HANDLE handle, HIDP_CAPS* caps) noexcept
        {
            PHIDP_PREPARSED_DATA preparsed = nullptr;
            if (!HidD_GetPreparsedData(handle, &preparsed) || !preparsed)
                return false;
            const NTSTATUS status = HidP_GetCaps(preparsed, caps);
            HidD_FreePreparsedData(preparsed);
            return status == HIDP_STATUS_SUCCESS;
        }

        bool IsGamepadCollection(HANDLE handle) noexcept
        {
            HIDP_CAPS caps{};
            if (!ReadCaps(handle, &caps))
                return false;
            if (caps.UsagePage != kUsagePageGenericDesktop)
                return false;
            return caps.Usage == kUsageGamepad || caps.Usage == kUsageJoystick;
        }
    }

    std::vector<PhysicalDeviceInfo> EnumeratePhysicalDualSense()
    {
        std::vector<PhysicalDeviceInfo> devices;
        GUID hidGuid{};
        HidD_GetHidGuid(&hidGuid);
        HDEVINFO set = SetupDiGetClassDevsW(
            &hidGuid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
        if (set == INVALID_HANDLE_VALUE)
            return devices;

        SP_DEVICE_INTERFACE_DATA iface{};
        iface.cbSize = sizeof(iface);
        for (DWORD index = 0; SetupDiEnumDeviceInterfaces(
                 set, nullptr, &hidGuid, index, &iface);
             ++index)
        {
            DWORD required = 0;
            SetupDiGetDeviceInterfaceDetailW(
                set, &iface, nullptr, 0, &required, nullptr);
            if (required == 0)
                continue;
            std::vector<uint8_t> store(required);
            auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(
                store.data());
            detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
            SP_DEVINFO_DATA devInfo{};
            devInfo.cbSize = sizeof(devInfo);
            if (!SetupDiGetDeviceInterfaceDetailW(
                    set, &iface, detail, required, nullptr, &devInfo))
            {
                continue;
            }

            HANDLE handle = CreateFileW(
                detail->DevicePath,
                GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE,
                nullptr,
                OPEN_EXISTING,
                FILE_ATTRIBUTE_NORMAL,
                nullptr);
            if (handle == INVALID_HANDLE_VALUE)
                continue;

            HIDD_ATTRIBUTES attrs{};
            attrs.Size = sizeof(attrs);
            const bool ok = HidD_GetAttributes(handle, &attrs) == TRUE;
            const bool gamepad = ok && IsGamepadCollection(handle);
            wchar_t serial[128]{};
            HidD_GetSerialNumberString(handle, serial, sizeof(serial));
            CloseHandle(handle);
            if (!ok || !IsPhysicalDualSense(attrs.VendorID, attrs.ProductID))
                continue;
            if (!gamepad)
                continue;

            PhysicalDeviceInfo info;
            info.deviceId = static_cast<uint32_t>(devices.size() + 1);
            info.vid = attrs.VendorID;
            info.pid = attrs.ProductID;
            info.edge = attrs.ProductID == kPhysicalDualSenseEdgePid;
            info.path = Narrow(detail->DevicePath);
            info.transport = DetectTransport(info.path);
            info.connected = true;
            info.serial = Narrow(serial);

            wchar_t instance[256]{};
            if (SetupDiGetDeviceInstanceIdW(
                    set, &devInfo, instance, 256, nullptr))
            {
                info.instanceId = Narrow(instance);
            }
            devices.push_back(info);
        }
        SetupDiDestroyDeviceInfoList(set);
        return devices;
    }

    struct PhysicalHidSession::Impl
    {
        HANDLE handle = INVALID_HANDLE_VALUE;
        HANDLE stopEvent = nullptr;
        HANDLE reportEvent = nullptr;
        HANDLE thread = nullptr;
        uint16_t inputReportLength = 0;
        uint8_t latest[128]{};
        DWORD latestLen = 0;
        LONG failed = 0;

        static DWORD WINAPI Thread(LPVOID param);
    };

    DWORD WINAPI PhysicalHidSession::Impl::Thread(LPVOID param)
    {
        auto* impl = static_cast<Impl*>(param);
        uint8_t buffer[128]{};
        while (WaitForSingleObject(impl->stopEvent, 0) != WAIT_OBJECT_0)
        {
            DWORD read = 0;
            if (!ReadFile(
                    impl->handle,
                    buffer,
                    impl->inputReportLength,
                    &read,
                    nullptr))
            {
                const DWORD err = GetLastError();
                if (err == ERROR_OPERATION_ABORTED)
                    continue;
                Log(LogLevel::Warn, "HID ReadFile failed win32=%lu len=%u",
                    static_cast<unsigned long>(err),
                    impl->inputReportLength);
                InterlockedExchange(&impl->failed, 1);
                break;
            }
            if (read == 0)
                continue;
            const DWORD copy = read < sizeof(impl->latest)
                ? read
                : static_cast<DWORD>(sizeof(impl->latest));
            std::memcpy(impl->latest, buffer, copy);
            impl->latestLen = copy;
            SetEvent(impl->reportEvent);
        }
        return 0;
    }

    PhysicalHidSession::PhysicalHidSession() = default;

    PhysicalHidSession::~PhysicalHidSession()
    {
        Close();
    }

    bool PhysicalHidSession::IsOpen() const noexcept
    {
        return m_impl != nullptr &&
               m_impl->handle != nullptr &&
               m_impl->handle != INVALID_HANDLE_VALUE;
    }

    uint16_t PhysicalHidSession::InputReportLength() const noexcept
    {
        return m_impl ? m_impl->inputReportLength : 0;
    }

    void PhysicalHidSession::Close()
    {
        if (!m_impl)
            return;
        if (m_impl->stopEvent)
            SetEvent(m_impl->stopEvent);
        if (m_impl->thread)
        {
            if (m_impl->handle && m_impl->handle != INVALID_HANDLE_VALUE)
                CancelSynchronousIo(m_impl->thread);
            WaitForSingleObject(m_impl->thread, 2000);
            CloseHandle(m_impl->thread);
        }
        if (m_impl->reportEvent)
            CloseHandle(m_impl->reportEvent);
        if (m_impl->stopEvent)
            CloseHandle(m_impl->stopEvent);
        if (m_impl->handle && m_impl->handle != INVALID_HANDLE_VALUE)
            CloseHandle(m_impl->handle);
        delete m_impl;
        m_impl = nullptr;
    }

    NimbusControllerError PhysicalHidSession::Open(const PhysicalDeviceInfo& device)
    {
        Close();
        if (device.path.empty())
            return NimbusControllerError::DeviceNotFound;

        HANDLE handle = OpenDevice(device.path, false);
        if (handle == INVALID_HANDLE_VALUE)
            return NimbusControllerError::DeviceDisconnected;

        HIDP_CAPS caps{};
        if (!ReadCaps(handle, &caps) || caps.InputReportByteLength == 0)
        {
            CloseHandle(handle);
            return NimbusControllerError::UnsupportedReport;
        }

        HidD_SetNumInputBuffers(handle, 16);
        if (device.transport == DualSenseTransport::Bluetooth)
            Log(LogLevel::Info, "Bluetooth DualSense opened; waiting for interrupt reports");

        auto* impl = new Impl();
        impl->handle = handle;
        impl->inputReportLength = caps.InputReportByteLength;
        impl->stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        impl->reportEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!impl->stopEvent || !impl->reportEvent)
        {
            if (impl->stopEvent)
                CloseHandle(impl->stopEvent);
            if (impl->reportEvent)
                CloseHandle(impl->reportEvent);
            CloseHandle(handle);
            delete impl;
            return NimbusControllerError::TransportFailure;
        }

        impl->thread = CreateThread(nullptr, 0, Impl::Thread, impl, 0, nullptr);
        if (!impl->thread)
        {
            CloseHandle(impl->stopEvent);
            CloseHandle(impl->reportEvent);
            CloseHandle(handle);
            delete impl;
            return NimbusControllerError::TransportFailure;
        }

        m_impl = impl;
        return NimbusControllerError::None;
    }

    NimbusControllerError PhysicalHidSession::Read(
        uint8_t* buffer,
        size_t capacity,
        size_t* bytesRead,
        uint32_t timeoutMs)
    {
        if (bytesRead)
            *bytesRead = 0;
        if (!IsOpen())
            return NimbusControllerError::DeviceDisconnected;
        if (!buffer || capacity < m_impl->inputReportLength)
            return NimbusControllerError::InvalidReport;
        if (InterlockedCompareExchange(&m_impl->failed, 0, 0) != 0)
            return NimbusControllerError::DeviceDisconnected;

        const DWORD wait = WaitForSingleObject(
            m_impl->reportEvent, timeoutMs == 0 ? 50 : timeoutMs);
        if (wait == WAIT_TIMEOUT)
            return NimbusControllerError::Timeout;
        if (wait != WAIT_OBJECT_0)
            return NimbusControllerError::DeviceDisconnected;

        const DWORD copy = m_impl->latestLen;
        std::memcpy(buffer, m_impl->latest, copy);
        if (bytesRead)
            *bytesRead = copy;
        return copy == 0
            ? NimbusControllerError::InvalidReport
            : NimbusControllerError::None;
    }

    NimbusControllerError ReadPhysicalReport(
        const PhysicalDeviceInfo& device,
        uint8_t* buffer,
        size_t capacity,
        size_t* bytesRead,
        uint32_t timeoutMs)
    {
        PhysicalHidSession session;
        const NimbusControllerError opened = session.Open(device);
        if (opened != NimbusControllerError::None)
            return opened;
        return session.Read(buffer, capacity, bytesRead, timeoutMs);
    }
}

#endif

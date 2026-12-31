/*
 * NimbusStream SDK — Windows native HID UMDF report sink
 * Namespace: nsdk::ctls::svr
 *
 * Opens the vendor control collection of a Nimbuzz UMDF device by serial
 * prefix (NIMBUZZ-XBOX|DS4|DUALSENSE-<slot>) and publishes encoded input
 * state with HidD_SetOutputReport. One disabled root UMDF devnode is
 * provisioned per player slot. The sink assigns that devnode its requested
 * HID profile and enables it only for the active lease (and once at startup, to
 * learn what the driver supports), so games never see three idle branded
 * controllers for every slot. Physical pads are skipped
 * because their serials do not use Nimbus-owned prefixes.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32

#include "../ControllerAttachment.h"
#include "../NimbuzzNativeHid.h"

#include <array>
#include <cstdint>
#include <mutex>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace nsdk::ctls::svr
{
    class WinNativeHidSink final : public INimbuzzNativeHidReportSink
    {
    public:
        WinNativeHidSink();
        ~WinNativeHidSink() override;

        bool OpenGamepadSlot(
            ControllerTargetProfile profile,
            uint8_t slot) noexcept override;
        void CloseGamepadSlot(
            ControllerTargetProfile profile,
            uint8_t slot) noexcept override;
        bool SubmitStateReport(
            ControllerTargetProfile profile,
            uint8_t slot,
            const uint8_t* report,
            size_t size) noexcept override;

    private:
        static constexpr size_t kFamilyCount = 3;

        static size_t FamilyIndex(ControllerTargetProfile profile) noexcept;
        static size_t HandleIndex(
            ControllerTargetProfile profile,
            uint8_t slot) noexcept;
        static std::wstring ExpectedSerial(
            ControllerTargetProfile profile,
            uint8_t slot);
        static size_t ExpectedReportSize(ControllerTargetProfile profile) noexcept;
        static uint8_t ControlReportId(ControllerTargetProfile profile) noexcept;

        static bool ConfigureAndEnableSlotDevice(
            ControllerTargetProfile profile,
            uint8_t slot,
            std::wstring* instanceId) noexcept;
        static bool DisableDeviceInstance(const std::wstring& instanceId) noexcept;
        static void DisableAllNimbuzzSlotDevices() noexcept;

        HANDLE OpenControlCollection(
            ControllerTargetProfile profile,
            uint8_t slot,
            bool* startedAsGeneric) noexcept;

        std::mutex m_mutex;
        std::array<HANDLE, kFamilyCount * MAX_GAMEPAD_SLOTS> m_handles{};
        // At most one identity can be active for a given player slot. The
        // devnode is disabled after its lease ends, removing it from the
        // guest-visible controller list rather than merely neutralizing it.
        std::array<std::wstring, MAX_GAMEPAD_SLOTS> m_activeDeviceInstances{};
        // The installed driver ignores HidProfile. Looked up once: updating the
        // driver on a guest includes restarting this service.
        bool m_driverIsGenericOnly = false;
    };
}

#endif

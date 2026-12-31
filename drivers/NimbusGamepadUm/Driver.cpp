/*++

Copyright (c) NimbusPlay. All rights reserved.

Module Name:

    Driver.cpp

Abstract:

    Driver entry point and AddDevice handling for the Nimbuzz virtual game pad
    HID minidriver.

Environment:

    User mode (UMDF 2)

--*/

#include "Device.h"

NTSTATUS
DriverEntry(
    _In_  PDRIVER_OBJECT    DriverObject,
    _In_  PUNICODE_STRING   RegistryPath
    )
/*++

Routine Description:

    DriverEntry initializes the driver and is the first routine called by the
    framework after the driver is loaded.

Arguments:

    DriverObject - Represents this instance of the driver.

    RegistryPath - The driver specific path in the registry.

Return Value:

    NTSTATUS

--*/
{
    WDF_DRIVER_CONFIG       config;
    NTSTATUS                status;

    KdPrint(("DriverEntry for NimbusGamepadUm\n"));

    WDF_DRIVER_CONFIG_INIT(&config, EvtDriverDeviceAdd);

    status = WdfDriverCreate(DriverObject,
                            RegistryPath,
                            WDF_NO_OBJECT_ATTRIBUTES,
                            &config,
                            WDF_NO_HANDLE);
    if (!NT_SUCCESS(status)) {
        KdPrint(("Error: WdfDriverCreate failed 0x%x\n", status));
        return status;
    }

    return status;
}

NTSTATUS
EvtDriverDeviceAdd(
    _In_    WDFDRIVER       Driver,
    _Inout_ PWDFDEVICE_INIT DeviceInit
    )
/*++

Routine Description:

    Called by the framework in response to AddDevice from the PnP manager. One
    devnode is created per player slot, so this runs once per virtual game pad.

Arguments:

    Driver - Handle to the framework driver object created in DriverEntry.

    DeviceInit - Pointer to a framework-allocated WDFDEVICE_INIT structure.

Return Value:

    NTSTATUS

--*/
{
    UNREFERENCED_PARAMETER(Driver);

    KdPrint(("Enter EvtDriverDeviceAdd\n"));

    return DeviceCreate(DeviceInit);
}

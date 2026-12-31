/*++

Copyright (c) NimbusPlay. All rights reserved.

Module Name:

    Driver.h

Abstract:

    Framework includes and driver-level declarations for the Nimbuzz virtual
    game pad HID minidriver.

Environment:

    User mode (UMDF 2)

--*/

#pragma once

#include <windows.h>

#include <wdf.h>

#include <hidport.h>  // WDK km headers, Include\<kit version>\km

#include <strsafe.h>

#include "NimbusGamepadHid.h"
#include "DualSenseHid.h"

//
// WdfDriverStubUm.lib is compiled as C, and its FxDriverEntryUmWorker resolves
// this driver's entry point by its undecorated name. Declaring it here without
// extern "C" gives the definition in Driver.cpp C++ linkage and the stub fails
// to link with "unresolved external symbol DriverEntry". The framework only
// ever calls EvtDriverDeviceAdd through the function pointer in
// WDF_DRIVER_CONFIG, so its linkage does not matter.
//
extern "C" DRIVER_INITIALIZE        DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD           EvtDriverDeviceAdd;

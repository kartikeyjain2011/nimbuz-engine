/*++

Copyright (c) NimbusPlay. All rights reserved.

Module Name:

    Device.cpp

Abstract:

    Device creation, queue creation and report handling for the Nimbuzz virtual
    game pad HID minidriver.

    Input flows in one direction only. The host stream service publishes a new
    game pad state with HidD_SetOutputReport on report 2 of the control
    collection; that path stores the state and immediately completes one
    IOCTL_HID_READ_REPORT request hidclass has parked in the manual queue.
    There is no polling timer, so a published state reaches hidclass as soon as
    it arrives.

Environment:

    User mode (UMDF 2)

--*/

#include "Device.h"

//
// Report descriptor returned for IOCTL_HID_GET_REPORT_DESCRIPTOR. The byte
// offsets in the comments are offsets into the input report including its report
// ID byte, and match the layout documented in NimbusGamepadHid.h.
//
extern const HID_REPORT_DESCRIPTOR g_NimbusGamepadReportDescriptor[] = {
    0x05, 0x01,                                 // USAGE_PAGE (Generic Desktop)
    0x09, 0x05,                                 // USAGE (Game Pad)
    0xA1, 0x01,                                 // COLLECTION (Application)
    0x85, NIMBUS_GAMEPAD_INPUT_REPORT_ID,       //   REPORT_ID (1)

    //
    // Buttons 1..11 - byte 1 and byte 2 bits 0..2
    //
    0x05, 0x09,                                 //   USAGE_PAGE (Button)
    0x19, 0x01,                                 //   USAGE_MINIMUM (Button 1)
    0x29, 0x0B,                                 //   USAGE_MAXIMUM (Button 11)
    0x15, 0x00,                                 //   LOGICAL_MINIMUM (0)
    0x25, 0x01,                                 //   LOGICAL_MAXIMUM (1)
    0x75, 0x01,                                 //   REPORT_SIZE (1)
    0x95, 0x0B,                                 //   REPORT_COUNT (11)
    0x81, 0x02,                                 //   INPUT (Data,Var,Abs)

    //
    // Byte 2 bits 3..7 - padding to a byte boundary
    //
    0x75, 0x01,                                 //   REPORT_SIZE (1)
    0x95, 0x05,                                 //   REPORT_COUNT (5)
    0x81, 0x03,                                 //   INPUT (Cnst,Var,Abs)

    //
    // Hat switch - byte 3 bits 0..3, then padding in bits 4..7
    //
    0x05, 0x01,                                 //   USAGE_PAGE (Generic Desktop)
    0x09, 0x39,                                 //   USAGE (Hat Switch)
    0x15, 0x00,                                 //   LOGICAL_MINIMUM (0)
    0x25, 0x07,                                 //   LOGICAL_MAXIMUM (7)
    0x35, 0x00,                                 //   PHYSICAL_MINIMUM (0)
    0x46, 0x3B, 0x01,                           //   PHYSICAL_MAXIMUM (315)
    0x65, 0x14,                                 //   UNIT (Eng Rot: Degrees)
    0x75, 0x04,                                 //   REPORT_SIZE (4)
    0x95, 0x01,                                 //   REPORT_COUNT (1)
    0x81, 0x42,                                 //   INPUT (Data,Var,Abs,Null)
    0x65, 0x00,                                 //   UNIT (None)
    0x75, 0x04,                                 //   REPORT_SIZE (4)
    0x95, 0x01,                                 //   REPORT_COUNT (1)
    0x81, 0x03,                                 //   INPUT (Cnst,Var,Abs)

    //
    // Thumbsticks - bytes 4..11, signed 16-bit, centered at zero
    //
    0x09, 0x30,                                 //   USAGE (X)
    0x09, 0x31,                                 //   USAGE (Y)
    0x09, 0x33,                                 //   USAGE (Rx)
    0x09, 0x34,                                 //   USAGE (Ry)
    0x16, 0x00, 0x80,                           //   LOGICAL_MINIMUM (-32768)
    0x26, 0xFF, 0x7F,                           //   LOGICAL_MAXIMUM (32767)
    0x36, 0x00, 0x80,                           //   PHYSICAL_MINIMUM (-32768)
    0x46, 0xFF, 0x7F,                           //   PHYSICAL_MAXIMUM (32767)
    0x75, 0x10,                                 //   REPORT_SIZE (16)
    0x95, 0x04,                                 //   REPORT_COUNT (4)
    0x81, 0x02,                                 //   INPUT (Data,Var,Abs)

    //
    // Analog triggers - bytes 12..13, unsigned 8-bit. These stay on the Generic
    // Desktop page: Unity's HID fallback maps a control only for Button and
    // Generic Desktop usages, so Simulation Controls Brake/Accelerator produce
    // no control at all there and the triggers become unreachable by any
    // binding. Generic Desktop also keeps them inside DirectInput's six named
    // axis GUIDs instead of an unspecified slider slot.
    //
    0x09, 0x32,                                 //   USAGE (Z)
    0x09, 0x35,                                 //   USAGE (Rz)
    0x15, 0x00,                                 //   LOGICAL_MINIMUM (0)
    0x26, 0xFF, 0x00,                           //   LOGICAL_MAXIMUM (255)
    0x35, 0x00,                                 //   PHYSICAL_MINIMUM (0)
    0x46, 0xFF, 0x00,                           //   PHYSICAL_MAXIMUM (255)
    0x75, 0x08,                                 //   REPORT_SIZE (8)
    0x95, 0x02,                                 //   REPORT_COUNT (2)
    0x81, 0x02,                                 //   INPUT (Data,Var,Abs)

    //
    // Bytes 14..15 - reserved, declared constant so the report length is fixed
    //
    0x75, 0x08,                                 //   REPORT_SIZE (8)
    0x95, 0x02,                                 //   REPORT_COUNT (2)
    0x81, 0x03,                                 //   INPUT (Cnst,Var,Abs)

    0xC0,                                       // END_COLLECTION

    //
    // Control channel, in its own vendor-defined top-level collection. The host
    // publishes a complete game pad state here; the payload is the same 15
    // bytes that follow the input report's report ID.
    //
    // It is a separate collection because Windows opens Generic Desktop usages
    // 0x04..0x05 in shared mode, so anything carried inside the game pad
    // collection is reachable by every process in the session. hidclass gives
    // each top-level collection its own PDO, so this one enumerates separately
    // and the INF can put a security descriptor on it. A vendor-defined usage
    // page is not in the table of collections Windows opens for system use.
    //
    // The state is an OUTPUT report, not a FEATURE report, because the host
    // only ever writes it. Feature reports are get/set by definition, so
    // declaring one would also hand any reader the current pad state.
    //
    0x06, 0x00, 0xFF,                           // USAGE_PAGE (Vendor Defined 0xFF00)
    0x09, 0x01,                                 // USAGE (Vendor Usage 1)
    0xA1, 0x01,                                 // COLLECTION (Application)
    0x85, NIMBUS_GAMEPAD_CONTROL_REPORT_ID,     //   REPORT_ID (2)
    0x09, 0x02,                                 //   USAGE (Vendor Usage 2)
    0x15, 0x00,                                 //   LOGICAL_MINIMUM (0)
    0x26, 0xFF, 0x00,                           //   LOGICAL_MAXIMUM (255)
    0x75, 0x08,                                 //   REPORT_SIZE (8)
    0x95, (UCHAR)NIMBUS_GAMEPAD_STATE_SIZE_CB,  //   REPORT_COUNT (15)
    0x91, 0x02,                                 //   OUTPUT (Data,Var,Abs)
    0xC0                                        // END_COLLECTION
};

//
// HID descriptor returned for IOCTL_HID_GET_DEVICE_DESCRIPTOR.
//
extern const HID_DESCRIPTOR g_NimbusGamepadHidDescriptor = {
    0x09,   // bLength - length of the HID descriptor
    0x21,   // bDescriptorType - HID
    0x0100, // bcdHID - HID specification release
    0x00,   // bCountry - not localized
    0x01,   // bNumDescriptors
    {
        {
            0x22,                                           // bDescriptorType - report
            (USHORT)sizeof(g_NimbusGamepadReportDescriptor)  // wDescriptorLength
        }
    }
};

//
// DualSense USB-sized input report (64 bytes including report ID 1) plus a
// vendor-defined host injection collection (report 0x80). Byte order follows
// the public DualSense USB input map. This is not a copy of Sony's descriptor.
//
extern const HID_REPORT_DESCRIPTOR g_NimbusDualSenseReportDescriptor[] = {
    0x05, 0x01,                                 // USAGE_PAGE (Generic Desktop)
    0x09, 0x05,                                 // USAGE (Game Pad)
    0xA1, 0x01,                                 // COLLECTION (Application)
    0x85, NIMBUS_DUALSENSE_INPUT_REPORT_ID,     //   REPORT_ID (1)

    0x09, 0x30,                                 //   USAGE (X)
    0x09, 0x31,                                 //   USAGE (Y)
    0x09, 0x32,                                 //   USAGE (Z)
    0x09, 0x35,                                 //   USAGE (Rz)
    0x15, 0x00,                                 //   LOGICAL_MINIMUM (0)
    0x26, 0xFF, 0x00,                           //   LOGICAL_MAXIMUM (255)
    0x75, 0x08,                                 //   REPORT_SIZE (8)
    0x95, 0x04,                                 //   REPORT_COUNT (4)
    0x81, 0x02,                                 //   INPUT (Data,Var,Abs)

    0x09, 0x33,                                 //   USAGE (Rx)
    0x09, 0x34,                                 //   USAGE (Ry)
    0x95, 0x02,                                 //   REPORT_COUNT (2)
    0x81, 0x02,                                 //   INPUT (Data,Var,Abs)

    0x06, 0x00, 0xFF,                           //   USAGE_PAGE (Vendor)
    0x09, 0x20,                                 //   USAGE (sequence)
    0x95, 0x01,                                 //   REPORT_COUNT (1)
    0x81, 0x02,                                 //   INPUT (Data,Var,Abs)

    0x05, 0x01,                                 //   USAGE_PAGE (Generic Desktop)
    0x09, 0x39,                                 //   USAGE (Hat Switch)
    0x15, 0x00,                                 //   LOGICAL_MINIMUM (0)
    0x25, 0x07,                                 //   LOGICAL_MAXIMUM (7)
    0x35, 0x00,                                 //   PHYSICAL_MINIMUM (0)
    0x46, 0x3B, 0x01,                           //   PHYSICAL_MAXIMUM (315)
    0x65, 0x14,                                 //   UNIT (Eng Rot: Degrees)
    0x75, 0x04,                                 //   REPORT_SIZE (4)
    0x95, 0x01,                                 //   REPORT_COUNT (1)
    0x81, 0x42,                                 //   INPUT (Data,Var,Abs,Null)
    0x65, 0x00,                                 //   UNIT (None)

    0x05, 0x09,                                 //   USAGE_PAGE (Button)
    0x19, 0x01,                                 //   USAGE_MINIMUM (Button 1)
    0x29, 0x0C,                                 //   USAGE_MAXIMUM (Button 12)
    0x15, 0x00,                                 //   LOGICAL_MINIMUM (0)
    0x25, 0x01,                                 //   LOGICAL_MAXIMUM (1)
    0x75, 0x01,                                 //   REPORT_SIZE (1)
    0x95, 0x0C,                                 //   REPORT_COUNT (12)
    0x81, 0x02,                                 //   INPUT (Data,Var,Abs)

    0x19, 0x0D,                                 //   USAGE_MINIMUM (Button 13)
    0x29, 0x14,                                 //   USAGE_MAXIMUM (Button 20)
    0x95, 0x08,                                 //   REPORT_COUNT (8)
    0x81, 0x02,                                 //   INPUT (Data,Var,Abs)

    0x19, 0x15,                                 //   USAGE_MINIMUM (Button 21)
    0x29, 0x18,                                 //   USAGE_MAXIMUM (Button 24)
    0x95, 0x04,                                 //   REPORT_COUNT (4)
    0x81, 0x02,                                 //   INPUT (Data,Var,Abs)
    0x75, 0x01,                                 //   REPORT_SIZE (1)
    0x95, 0x04,                                 //   REPORT_COUNT (4)
    0x81, 0x03,                                 //   INPUT (Cnst,Var,Abs)

    0x06, 0x00, 0xFF,                           //   USAGE_PAGE (Vendor)
    0x09, 0x21,                                 //   USAGE (extended DualSense body)
    0x15, 0x00,                                 //   LOGICAL_MINIMUM (0)
    0x26, 0xFF, 0x00,                           //   LOGICAL_MAXIMUM (255)
    0x75, 0x08,                                 //   REPORT_SIZE (8)
    0x95, 0x34,                                 //   REPORT_COUNT (52)
    0x81, 0x02,                                 //   INPUT (Data,Var,Abs)
    0xC0,                                       // END_COLLECTION

    0x06, 0x00, 0xFF,                           // USAGE_PAGE (Vendor Defined)
    0x09, 0x01,                                 // USAGE (Vendor Usage 1)
    0xA1, 0x01,                                 // COLLECTION (Application)
    0x85, NIMBUS_DUALSENSE_CONTROL_REPORT_ID,   //   REPORT_ID (0x80)
    0x09, 0x02,                                 //   USAGE (Vendor Usage 2)
    0x15, 0x00,                                 //   LOGICAL_MINIMUM (0)
    0x26, 0xFF, 0x00,                           //   LOGICAL_MAXIMUM (255)
    0x75, 0x08,                                 //   REPORT_SIZE (8)
    0x95, NIMBUS_DUALSENSE_PAYLOAD_SIZE_CB,     //   REPORT_COUNT (63)
    0x91, 0x02,                                 //   OUTPUT (Data,Var,Abs)
    0xC0                                        // END_COLLECTION
};

extern const HID_DESCRIPTOR g_NimbusDualSenseHidDescriptor = {
    0x09,
    0x21,
    0x0100,
    0x00,
    0x01,
    {
        {
            0x22,
            (USHORT)sizeof(g_NimbusDualSenseReportDescriptor)
        }
    }
};

//
// DualShock 4 USB-sized input report (64 bytes including report ID 1). Field
// order matches the public USB DualShock 4 input map (sticks, hat+buttons,
// analog triggers, then vendor remainder). Not a copy of Sony's descriptor.
//
extern const HID_REPORT_DESCRIPTOR g_NimbusDualShock4ReportDescriptor[] = {
    0x05, 0x01,                                 // USAGE_PAGE (Generic Desktop)
    0x09, 0x05,                                 // USAGE (Game Pad)
    0xA1, 0x01,                                 // COLLECTION (Application)
    0x85, NIMBUS_DUALSENSE_INPUT_REPORT_ID,     //   REPORT_ID (1)

    0x09, 0x30,                                 //   USAGE (X)
    0x09, 0x31,                                 //   USAGE (Y)
    0x09, 0x32,                                 //   USAGE (Z)
    0x09, 0x35,                                 //   USAGE (Rz)
    0x15, 0x00,                                 //   LOGICAL_MINIMUM (0)
    0x26, 0xFF, 0x00,                           //   LOGICAL_MAXIMUM (255)
    0x75, 0x08,                                 //   REPORT_SIZE (8)
    0x95, 0x04,                                 //   REPORT_COUNT (4)
    0x81, 0x02,                                 //   INPUT (Data,Var,Abs)

    0x05, 0x01,                                 //   USAGE_PAGE (Generic Desktop)
    0x09, 0x39,                                 //   USAGE (Hat Switch)
    0x15, 0x00,                                 //   LOGICAL_MINIMUM (0)
    0x25, 0x07,                                 //   LOGICAL_MAXIMUM (7)
    0x35, 0x00,                                 //   PHYSICAL_MINIMUM (0)
    0x46, 0x3B, 0x01,                           //   PHYSICAL_MAXIMUM (315)
    0x65, 0x14,                                 //   UNIT (Eng Rot: Degrees)
    0x75, 0x04,                                 //   REPORT_SIZE (4)
    0x95, 0x01,                                 //   REPORT_COUNT (1)
    0x81, 0x42,                                 //   INPUT (Data,Var,Abs,Null)
    0x65, 0x00,                                 //   UNIT (None)

    0x05, 0x09,                                 //   USAGE_PAGE (Button)
    0x19, 0x01,                                 //   USAGE_MINIMUM (Button 1)
    0x29, 0x0C,                                 //   USAGE_MAXIMUM (Button 12)
    0x15, 0x00,                                 //   LOGICAL_MINIMUM (0)
    0x25, 0x01,                                 //   LOGICAL_MAXIMUM (1)
    0x75, 0x01,                                 //   REPORT_SIZE (1)
    0x95, 0x0C,                                 //   REPORT_COUNT (12)
    0x81, 0x02,                                 //   INPUT (Data,Var,Abs)

    0x19, 0x0D,                                 //   USAGE_MINIMUM (Button 13)
    0x29, 0x14,                                 //   USAGE_MAXIMUM (Button 20)
    0x95, 0x08,                                 //   REPORT_COUNT (8)
    0x81, 0x02,                                 //   INPUT (Data,Var,Abs)

    0x05, 0x01,                                 //   USAGE_PAGE (Generic Desktop)
    0x09, 0x33,                                 //   USAGE (Rx)
    0x09, 0x34,                                 //   USAGE (Ry)
    0x15, 0x00,                                 //   LOGICAL_MINIMUM (0)
    0x26, 0xFF, 0x00,                           //   LOGICAL_MAXIMUM (255)
    0x75, 0x08,                                 //   REPORT_SIZE (8)
    0x95, 0x02,                                 //   REPORT_COUNT (2)
    0x81, 0x02,                                 //   INPUT (Data,Var,Abs)

    0x06, 0x00, 0xFF,                           //   USAGE_PAGE (Vendor)
    0x09, 0x21,                                 //   USAGE (extended DualShock 4 body)
    0x15, 0x00,                                 //   LOGICAL_MINIMUM (0)
    0x26, 0xFF, 0x00,                           //   LOGICAL_MAXIMUM (255)
    0x75, 0x08,                                 //   REPORT_SIZE (8)
    0x95, 0x36,                                 //   REPORT_COUNT (54)
    0x81, 0x02,                                 //   INPUT (Data,Var,Abs)
    0xC0,                                       // END_COLLECTION

    0x06, 0x00, 0xFF,                           // USAGE_PAGE (Vendor Defined)
    0x09, 0x01,                                 // USAGE (Vendor Usage 1)
    0xA1, 0x01,                                 // COLLECTION (Application)
    0x85, NIMBUS_DUALSENSE_CONTROL_REPORT_ID,   //   REPORT_ID (0x80)
    0x09, 0x02,                                 //   USAGE (Vendor Usage 2)
    0x15, 0x00,                                 //   LOGICAL_MINIMUM (0)
    0x26, 0xFF, 0x00,                           //   LOGICAL_MAXIMUM (255)
    0x75, 0x08,                                 //   REPORT_SIZE (8)
    0x95, NIMBUS_DUALSENSE_PAYLOAD_SIZE_CB,     //   REPORT_COUNT (63)
    0x91, 0x02,                                 //   OUTPUT (Data,Var,Abs)
    0xC0                                        // END_COLLECTION
};

extern const HID_DESCRIPTOR g_NimbusDualShock4HidDescriptor = {
    0x09,
    0x21,
    0x0100,
    0x00,
    0x01,
    {
        {
            0x22,
            (USHORT)sizeof(g_NimbusDualShock4ReportDescriptor)
        }
    }
};

static BOOLEAN
NimbusProfileUsesConsoleHid(
    _In_ ULONG HidProfile
    )
{
    return HidProfile == NIMBUS_HID_PROFILE_DUALSENSE ||
           HidProfile == NIMBUS_HID_PROFILE_DUALSHOCK4;
}

static VOID
NimbusApplyHidProfileIdentity(
    _Inout_ PDEVICE_CONTEXT DeviceContext
    )
{
    PHID_DEVICE_ATTRIBUTES hidAttributes = &DeviceContext->HidDeviceAttributes;
    RtlZeroMemory(hidAttributes, sizeof(HID_DEVICE_ATTRIBUTES));
    hidAttributes->Size = sizeof(HID_DEVICE_ATTRIBUTES);

    switch (DeviceContext->HidProfile) {
    case NIMBUS_HID_PROFILE_DUALSENSE:
        hidAttributes->VendorID      = NIMBUS_DUALSENSE_GUEST_VID;
        hidAttributes->ProductID     = NIMBUS_DUALSENSE_GUEST_PID;
        hidAttributes->VersionNumber = NIMBUS_DUALSENSE_VERSION;
        DeviceContext->HidDescriptor = g_NimbusDualSenseHidDescriptor;
        DeviceContext->ReportDescriptor = g_NimbusDualSenseReportDescriptor;
        DeviceContext->ReportDescriptorLength =
            (USHORT)sizeof(g_NimbusDualSenseReportDescriptor);
        break;

    case NIMBUS_HID_PROFILE_DUALSHOCK4:
        hidAttributes->VendorID      = NIMBUS_DS4_GUEST_VID;
        hidAttributes->ProductID     = NIMBUS_DS4_GUEST_PID;
        hidAttributes->VersionNumber = NIMBUS_DS4_VERSION;
        DeviceContext->HidDescriptor = g_NimbusDualShock4HidDescriptor;
        DeviceContext->ReportDescriptor = g_NimbusDualShock4ReportDescriptor;
        DeviceContext->ReportDescriptorLength =
            (USHORT)sizeof(g_NimbusDualShock4ReportDescriptor);
        break;

    case NIMBUS_HID_PROFILE_XBOX:
        hidAttributes->VendorID      = NIMBUS_XBOX_GUEST_VID;
        hidAttributes->ProductID     = NIMBUS_XBOX_GUEST_PID;
        hidAttributes->VersionNumber = NIMBUS_XBOX_VERSION;
        DeviceContext->HidDescriptor = g_NimbusGamepadHidDescriptor;
        DeviceContext->ReportDescriptor = g_NimbusGamepadReportDescriptor;
        DeviceContext->ReportDescriptorLength =
            (USHORT)sizeof(g_NimbusGamepadReportDescriptor);
        break;

    default:
        hidAttributes->VendorID      = NIMBUS_GAMEPAD_VID;
        hidAttributes->ProductID     = NIMBUS_GAMEPAD_PID;
        hidAttributes->VersionNumber = NIMBUS_GAMEPAD_VERSION;
        DeviceContext->HidDescriptor = g_NimbusGamepadHidDescriptor;
        DeviceContext->ReportDescriptor = g_NimbusGamepadReportDescriptor;
        DeviceContext->ReportDescriptorLength =
            (USHORT)sizeof(g_NimbusGamepadReportDescriptor);
        break;
    }
}

static PCWSTR
NimbusSerialPrefixForProfile(
    _In_ ULONG HidProfile
    )
{
    switch (HidProfile) {
    case NIMBUS_HID_PROFILE_DUALSENSE:
        return NIMBUS_DUALSENSE_SERIAL_PREFIX;
    case NIMBUS_HID_PROFILE_DUALSHOCK4:
        return NIMBUS_DS4_SERIAL_PREFIX;
    case NIMBUS_HID_PROFILE_XBOX:
        return NIMBUS_XBOX_SERIAL_PREFIX;
    default:
        return NIMBUS_GAMEPAD_SERIAL_PREFIX;
    }
}

static PCWSTR
NimbusManufacturerForProfile(
    _In_ ULONG HidProfile
    )
{
    switch (HidProfile) {
    case NIMBUS_HID_PROFILE_DUALSENSE:
        return NIMBUS_DUALSENSE_MANUFACTURER_STRING;
    case NIMBUS_HID_PROFILE_DUALSHOCK4:
        return NIMBUS_DS4_MANUFACTURER_STRING;
    case NIMBUS_HID_PROFILE_XBOX:
        return NIMBUS_XBOX_MANUFACTURER_STRING;
    default:
        return NIMBUS_GAMEPAD_MANUFACTURER_STRING;
    }
}

static PCWSTR
NimbusProductForProfile(
    _In_ ULONG HidProfile
    )
{
    switch (HidProfile) {
    case NIMBUS_HID_PROFILE_DUALSENSE:
        return NIMBUS_DUALSENSE_PRODUCT_STRING;
    case NIMBUS_HID_PROFILE_DUALSHOCK4:
        return NIMBUS_DS4_PRODUCT_STRING;
    case NIMBUS_HID_PROFILE_XBOX:
        return NIMBUS_XBOX_PRODUCT_STRING;
    default:
        return NIMBUS_GAMEPAD_PRODUCT_STRING;
    }
}

EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL EvtIoDeviceControl;

NTSTATUS
DeviceCreate(
    _Inout_ PWDFDEVICE_INIT DeviceInit
    )
/*++

Routine Description:

    Creates one virtual game pad device and its queues, and resolves the player
    slot this devnode represents.

Arguments:

    DeviceInit - Pointer to a framework-allocated WDFDEVICE_INIT structure.

Return Value:

    NTSTATUS

--*/
{
    NTSTATUS                status;
    NTSTATUS                slotStatus;
    HRESULT                 hr;
    WDF_OBJECT_ATTRIBUTES   deviceAttributes;
    WDF_OBJECT_ATTRIBUTES   lockAttributes;
    WDFDEVICE               device;
    PDEVICE_CONTEXT         deviceContext;

    //
    // Mark ourselves as a filter, which also relinquishes power policy ownership
    //
    WdfFdoInitSetFilter(DeviceInit);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(
                            &deviceAttributes,
                            DEVICE_CONTEXT);

    status = WdfDeviceCreate(&DeviceInit,
                            &deviceAttributes,
                            &device);
    if (!NT_SUCCESS(status)) {
        KdPrint(("Error: WdfDeviceCreate failed 0x%x\n", status));
        return status;
    }

    deviceContext = GetDeviceContext(device);
    deviceContext->Device = device;

    WDF_OBJECT_ATTRIBUTES_INIT(&lockAttributes);
    lockAttributes.ParentObject = device;

    status = WdfWaitLockCreate(&lockAttributes, &deviceContext->StateLock);
    if (!NT_SUCCESS(status)) {
        KdPrint(("Error: WdfWaitLockCreate failed 0x%x\n", status));
        return status;
    }

    deviceContext->HidProfile = NIMBUS_HID_PROFILE_GENERIC;
    (void)ReadHidProfileFromRegistry(device, &deviceContext->HidProfile);

    //
    // A released stick is exactly zero on a signed axis, so only the hat needs
    // an explicit resting value.
    //
    deviceContext->State.HatSwitch = NIMBUS_GAMEPAD_HAT_CENTERED;
    RtlZeroMemory(&deviceContext->DualSenseInput, sizeof(deviceContext->DualSenseInput));
    deviceContext->DualSenseInput.ReportId = NIMBUS_DUALSENSE_INPUT_REPORT_ID;
    if (deviceContext->HidProfile == NIMBUS_HID_PROFILE_DUALSENSE) {
        deviceContext->DualSenseInput.Payload[32] = 0x80; // touch 0 inactive
        deviceContext->DualSenseInput.Payload[36] = 0x80; // touch 1 inactive
        deviceContext->DualSenseInput.Payload[52] = 0x2A; // wired full
    }

    NimbusApplyHidProfileIdentity(deviceContext);

    //
    // A missing or out-of-range PlayerSlot is not fatal: the device still works,
    // it just reports slot 0 in its serial number.
    //
    slotStatus = ReadPlayerSlotFromRegistry(device, &deviceContext->PlayerSlot);
    if (!NT_SUCCESS(slotStatus)) {
        KdPrint(("Falling back to player slot 0, PlayerSlot unusable 0x%x\n", slotStatus));
    }

    hr = StringCchPrintfW(deviceContext->SerialNumber,
                            NIMBUS_GAMEPAD_SERIAL_CCH,
                            L"%s%lu",
                            NimbusSerialPrefixForProfile(deviceContext->HidProfile),
                            deviceContext->PlayerSlot);
    if (FAILED(hr)) {
        KdPrint(("Error: serial number formatting failed 0x%x\n", hr));
        return STATUS_UNSUCCESSFUL;
    }

    status = QueueCreate(device,
                         &deviceContext->DefaultQueue);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = ManualQueueCreate(device,
                               &deviceContext->ManualQueue);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    return status;
}

NTSTATUS
QueueCreate(
    _In_  WDFDEVICE         Device,
    _Out_ WDFQUEUE          *Queue
    )
/*++

Routine Description:

    Creates the default, parallel I/O queue that processes IOCTLs from
    hidclass.sys.

Arguments:

    Device - Handle to a framework device object.

    Queue - Output pointer to a framework I/O queue handle, on success.

Return Value:

    NTSTATUS

--*/
{
    NTSTATUS                status;
    WDF_IO_QUEUE_CONFIG     queueConfig;
    WDF_OBJECT_ATTRIBUTES   queueAttributes;
    WDFQUEUE                queue;
    PQUEUE_CONTEXT          queueContext;

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(
                            &queueConfig,
                            WdfIoQueueDispatchParallel);

    //
    // hidclass uses INTERNAL_IOCTL, which UMDF does not support. mshidumdf.sys
    // converts those requests to DEVICE_CONTROL before they reach this stack.
    //
    queueConfig.EvtIoDeviceControl = EvtIoDeviceControl;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(
                            &queueAttributes,
                            QUEUE_CONTEXT);

    status = WdfIoQueueCreate(
                            Device,
                            &queueConfig,
                            &queueAttributes,
                            &queue);
    if (!NT_SUCCESS(status)) {
        KdPrint(("WdfIoQueueCreate failed 0x%x\n", status));
        return status;
    }

    queueContext = GetQueueContext(queue);
    queueContext->Queue         = queue;
    queueContext->DeviceContext = GetDeviceContext(Device);

    *Queue = queue;
    return status;
}

NTSTATUS
ManualQueueCreate(
    _In_  WDFDEVICE         Device,
    _Out_ WDFQUEUE          *Queue
    )
/*++

Routine Description:

    Creates the manual I/O queue that holds IOCTL_HID_READ_REPORT requests
    forwarded from the default queue until the host publishes a new state.

Arguments:

    Device - Handle to a framework device object.

    Queue - Output pointer to a framework I/O queue handle, on success.

Return Value:

    NTSTATUS

--*/
{
    NTSTATUS                status;
    WDF_IO_QUEUE_CONFIG     queueConfig;
    WDFQUEUE                queue;

    WDF_IO_QUEUE_CONFIG_INIT(
                            &queueConfig,
                            WdfIoQueueDispatchManual);

    status = WdfIoQueueCreate(
                            Device,
                            &queueConfig,
                            WDF_NO_OBJECT_ATTRIBUTES,
                            &queue);
    if (!NT_SUCCESS(status)) {
        KdPrint(("WdfIoQueueCreate (manual) failed 0x%x\n", status));
        return status;
    }

    *Queue = queue;
    return status;
}

VOID
EvtIoDeviceControl(
    _In_  WDFQUEUE          Queue,
    _In_  WDFREQUEST        Request,
    _In_  size_t            OutputBufferLength,
    _In_  size_t            InputBufferLength,
    _In_  ULONG             IoControlCode
    )
/*++

Routine Description:

    Handles the IOCTL_HID_Xxx and IOCTL_UMDF_HID_Xxx codes hidclass sends to a
    HID minidriver.

Arguments:

    Queue - A handle to the queue object that is associated with the I/O request.

    Request - A handle to a framework request object.

    OutputBufferLength - The length, in bytes, of the request's output buffer.

    InputBufferLength - The length, in bytes, of the request's input buffer.

    IoControlCode - The IOCTL associated with the request.

Return Value:

    VOID

--*/
{
    NTSTATUS                status;
    BOOLEAN                 completeRequest = TRUE;
    WDFDEVICE               device = WdfIoQueueGetDevice(Queue);
    PDEVICE_CONTEXT         deviceContext = GetDeviceContext(device);
    PQUEUE_CONTEXT          queueContext = GetQueueContext(Queue);
    UNREFERENCED_PARAMETER  (OutputBufferLength);
    UNREFERENCED_PARAMETER  (InputBufferLength);

    switch (IoControlCode)
    {
    case IOCTL_HID_GET_DEVICE_DESCRIPTOR:   // METHOD_NEITHER
        _Analysis_assume_(deviceContext->HidDescriptor.bLength != 0);
        status = RequestCopyFromBuffer(Request,
                            &deviceContext->HidDescriptor,
                            deviceContext->HidDescriptor.bLength);
        break;

    case IOCTL_HID_GET_DEVICE_ATTRIBUTES:   // METHOD_NEITHER
        status = RequestCopyFromBuffer(Request,
                            &deviceContext->HidDeviceAttributes,
                            sizeof(HID_DEVICE_ATTRIBUTES));
        break;

    case IOCTL_HID_GET_REPORT_DESCRIPTOR:   // METHOD_NEITHER
        status = RequestCopyFromBuffer(Request,
                            (PVOID)deviceContext->ReportDescriptor,
                            deviceContext->ReportDescriptorLength);
        break;

    case IOCTL_HID_READ_REPORT:             // METHOD_NEITHER
        status = ReadReport(queueContext, Request, &completeRequest);
        break;

    //
    // HID minidriver IOCTLs use HID_XFER_PACKET, which contains an embedded
    // pointer. UMDF cannot marshal embedded pointers between processes, so
    // mshidumdf.sys rewrites those requests as IOCTL_UMDF_HID_Xxx with the
    // report buffer and the report ID passed as two separate buffers.
    //
    case IOCTL_UMDF_HID_SET_OUTPUT_REPORT:  // METHOD_NEITHER
        status = SetOutputReport(queueContext, Request);
        break;

    case IOCTL_UMDF_HID_GET_INPUT_REPORT:   // METHOD_NEITHER
        status = GetInputReport(queueContext, Request);
        break;

    case IOCTL_HID_GET_STRING:              // METHOD_NEITHER
        status = GetString(queueContext, Request);
        break;

    case IOCTL_HID_GET_INDEXED_STRING:      // METHOD_OUT_DIRECT
        status = GetIndexedString(queueContext, Request);
        break;

    //
    // The device declares no feature report and no output report on the game
    // pad collection, and makes no rumble or force feedback claim. Feature
    // requests and any output report outside the control collection therefore
    // fall through to the not-implemented path, along with the IOCTLs a virtual
    // device has nothing to do for.
    //
    default:
        status = STATUS_NOT_IMPLEMENTED;
        break;
    }

    if (completeRequest) {
        WdfRequestComplete(Request, status);
    }
}

NTSTATUS
RequestCopyFromBuffer(
    _In_  WDFREQUEST        Request,
    _In_  PVOID             SourceBuffer,
    _When_(NumBytesToCopyFrom == 0, __drv_reportError(NumBytesToCopyFrom cannot be zero))
    _In_  size_t            NumBytesToCopyFrom
    )
/*++

Routine Description:

    Copies the specified bytes to the request's output memory.

Arguments:

    Request - A handle to a framework request object.

    SourceBuffer - The buffer to copy data from.

    NumBytesToCopyFrom - The length, in bytes, of data to be copied.

Return Value:

    NTSTATUS

--*/
{
    NTSTATUS                status;
    WDFMEMORY               memory;
    size_t                  outputBufferLength;

    status = WdfRequestRetrieveOutputMemory(Request, &memory);
    if (!NT_SUCCESS(status)) {
        KdPrint(("WdfRequestRetrieveOutputMemory failed 0x%x\n", status));
        return status;
    }

    WdfMemoryGetBuffer(memory, &outputBufferLength);
    if (outputBufferLength < NumBytesToCopyFrom) {
        status = STATUS_INVALID_BUFFER_SIZE;
        KdPrint(("RequestCopyFromBuffer: buffer too small. Size %d, expect %d\n",
                (int)outputBufferLength, (int)NumBytesToCopyFrom));
        return status;
    }

    status = WdfMemoryCopyFromBuffer(memory,
                                    0,
                                    SourceBuffer,
                                    NumBytesToCopyFrom);
    if (!NT_SUCCESS(status)) {
        KdPrint(("WdfMemoryCopyFromBuffer failed 0x%x\n", status));
        return status;
    }

    WdfRequestSetInformation(Request, NumBytesToCopyFrom);
    return status;
}

NTSTATUS
ReadReport(
    _In_  PQUEUE_CONTEXT    QueueContext,
    _In_  WDFREQUEST        Request,
    _Always_(_Out_)
          BOOLEAN*          CompleteRequest
    )
/*++

Routine Description:

    Handles IOCTL_HID_READ_REPORT by parking the request in the manual queue
    until the host publishes a new state. If forwarding fails, the caller must
    complete the request itself.

Arguments:

    QueueContext - The object context associated with the queue.

    Request - A handle to a framework request object.

    CompleteRequest - Set to FALSE when the request has been forwarded.

Return Value:

    NTSTATUS

--*/
{
    NTSTATUS                status;

    status = WdfRequestForwardToIoQueue(
                            Request,
                            QueueContext->DeviceContext->ManualQueue);
    if (!NT_SUCCESS(status)) {
        KdPrint(("WdfRequestForwardToIoQueue failed with 0x%x\n", status));
        *CompleteRequest = TRUE;
    }
    else {
        *CompleteRequest = FALSE;
    }

    return status;
}

VOID
CompletePendingReadReports(
    _In_  PDEVICE_CONTEXT   DeviceContext
    )
/*++

Routine Description:

    Completes every IOCTL_HID_READ_REPORT request parked in the manual queue with
    the current game pad state. Called when the host publishes a new state, so
    hidclass observes state changes without polling.

Arguments:

    DeviceContext - The device's object context.

Return Value:

    VOID

--*/
{
    NTSTATUS                        status;
    WDFREQUEST                      request;
    NIMBUS_GAMEPAD_INPUT_REPORT     genericReport;
    NIMBUS_DUALSENSE_INPUT_REPORT   dualSenseReport;
    PVOID                           report;
    size_t                          reportSize;

    WdfWaitLockAcquire(DeviceContext->StateLock, NULL);
    if (NimbusProfileUsesConsoleHid(DeviceContext->HidProfile)) {
        dualSenseReport = DeviceContext->DualSenseInput;
        dualSenseReport.ReportId = NIMBUS_DUALSENSE_INPUT_REPORT_ID;
        report = &dualSenseReport;
        reportSize = sizeof(dualSenseReport);
    }
    else {
        genericReport.ReportId = NIMBUS_GAMEPAD_INPUT_REPORT_ID;
        genericReport.State = DeviceContext->State;
        report = &genericReport;
        reportSize = sizeof(genericReport);
    }
    WdfWaitLockRelease(DeviceContext->StateLock);

    //
    // Exactly one request per published state, never a drain. hidclass submits
    // IOCTL_HID_READ_REPORT in ping-pong fashion, so it can resubmit before a
    // draining loop exits; the loop would then retrieve the new request and
    // complete it with this same unchanged state, spinning and flooding
    // duplicate input reports from a single publish.
    //
    status = WdfIoQueueRetrieveNextRequest(
                        DeviceContext->ManualQueue,
                        &request);
    if (NT_SUCCESS(status)) {
        status = RequestCopyFromBuffer(request, report, reportSize);
        WdfRequestComplete(request, status);
    }
}

NTSTATUS
SetOutputReport(
    _In_  PQUEUE_CONTEXT    QueueContext,
    _In_  WDFREQUEST        Request
    )
/*++

Routine Description:

    Handles IOCTL_UMDF_HID_SET_OUTPUT_REPORT. This is how the host stream
    service publishes a new game pad state, by writing the control collection's
    output report with HidD_SetOutputReport.

Arguments:

    QueueContext - The object context associated with the queue.

    Request - A handle to a framework request object.

Return Value:

    NTSTATUS

--*/
{
    NTSTATUS                        status;
    HID_XFER_PACKET                 packet;
    ULONG                           reportSize;
    PNIMBUS_GAMEPAD_CONTROL_REPORT  controlReport;
    PNIMBUS_DUALSENSE_CONTROL_REPORT dualSenseControl;
    PDEVICE_CONTEXT                 deviceContext = QueueContext->DeviceContext;

    status = RequestGetHidXferPacket_ToWriteToDevice(
                            Request,
                            &packet);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    if (NimbusProfileUsesConsoleHid(deviceContext->HidProfile)) {
        if (packet.reportId != NIMBUS_DUALSENSE_CONTROL_REPORT_ID) {
            status = STATUS_INVALID_PARAMETER;
            KdPrint(("SetOutputReport: invalid console HID report id %d\n", packet.reportId));
            return status;
        }
        reportSize = sizeof(NIMBUS_DUALSENSE_CONTROL_REPORT);
        if (packet.reportBufferLen < reportSize) {
            status = STATUS_INVALID_BUFFER_SIZE;
            return status;
        }
        dualSenseControl = (PNIMBUS_DUALSENSE_CONTROL_REPORT)packet.reportBuffer;
        WdfWaitLockAcquire(deviceContext->StateLock, NULL);
        deviceContext->DualSenseInput.ReportId = NIMBUS_DUALSENSE_INPUT_REPORT_ID;
        RtlCopyMemory(deviceContext->DualSenseInput.Payload,
                      dualSenseControl->Payload,
                      NIMBUS_DUALSENSE_PAYLOAD_SIZE_CB);
        WdfWaitLockRelease(deviceContext->StateLock);
        CompletePendingReadReports(deviceContext);
        WdfRequestSetInformation(Request, reportSize);
        return status;
    }

    if (packet.reportId != NIMBUS_GAMEPAD_CONTROL_REPORT_ID) {
        status = STATUS_INVALID_PARAMETER;
        KdPrint(("SetOutputReport: invalid report id %d\n", packet.reportId));
        return status;
    }

    reportSize = sizeof(NIMBUS_GAMEPAD_CONTROL_REPORT);

    if (packet.reportBufferLen < reportSize) {
        status = STATUS_INVALID_BUFFER_SIZE;
        KdPrint(("SetOutputReport: invalid input buffer. size %d, expect %d\n",
                            packet.reportBufferLen, reportSize));
        return status;
    }

    controlReport = (PNIMBUS_GAMEPAD_CONTROL_REPORT)packet.reportBuffer;

    WdfWaitLockAcquire(deviceContext->StateLock, NULL);
    deviceContext->State = controlReport->State;
    WdfWaitLockRelease(deviceContext->StateLock);

    CompletePendingReadReports(deviceContext);

    WdfRequestSetInformation(Request, reportSize);
    return status;
}

NTSTATUS
GetInputReport(
    _In_  PQUEUE_CONTEXT    QueueContext,
    _In_  WDFREQUEST        Request
    )
/*++

Routine Description:

    Handles IOCTL_UMDF_HID_GET_INPUT_REPORT, the synchronous read of the current
    game pad state.

Arguments:

    QueueContext - The object context associated with the queue.

    Request - A handle to a framework request object.

Return Value:

    NTSTATUS

--*/
{
    NTSTATUS                        status;
    HID_XFER_PACKET                 packet;
    ULONG                           reportSize;
    NIMBUS_GAMEPAD_INPUT_REPORT     inputReport;
    NIMBUS_DUALSENSE_INPUT_REPORT   dualSenseReport;
    PDEVICE_CONTEXT                 deviceContext = QueueContext->DeviceContext;

    status = RequestGetHidXferPacket_ToReadFromDevice(
                            Request,
                            &packet);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    if (NimbusProfileUsesConsoleHid(deviceContext->HidProfile)) {
        if (packet.reportId != NIMBUS_DUALSENSE_INPUT_REPORT_ID) {
            return STATUS_INVALID_PARAMETER;
        }
        reportSize = sizeof(NIMBUS_DUALSENSE_INPUT_REPORT);
        if (packet.reportBufferLen < reportSize) {
            return STATUS_INVALID_BUFFER_SIZE;
        }
        WdfWaitLockAcquire(deviceContext->StateLock, NULL);
        dualSenseReport = deviceContext->DualSenseInput;
        WdfWaitLockRelease(deviceContext->StateLock);
        dualSenseReport.ReportId = NIMBUS_DUALSENSE_INPUT_REPORT_ID;
        RtlCopyMemory(packet.reportBuffer, &dualSenseReport, reportSize);
        WdfRequestSetInformation(Request, reportSize);
        return status;
    }

    if (packet.reportId != NIMBUS_GAMEPAD_INPUT_REPORT_ID) {
        status = STATUS_INVALID_PARAMETER;
        KdPrint(("GetInputReport: invalid report id %d\n", packet.reportId));
        return status;
    }

    reportSize = sizeof(NIMBUS_GAMEPAD_INPUT_REPORT);

    if (packet.reportBufferLen < reportSize) {
        status = STATUS_INVALID_BUFFER_SIZE;
        KdPrint(("GetInputReport: output buffer too small. Size %d, expect %d\n",
                            packet.reportBufferLen, reportSize));
        return status;
    }

    inputReport.ReportId = NIMBUS_GAMEPAD_INPUT_REPORT_ID;

    WdfWaitLockAcquire(deviceContext->StateLock, NULL);
    inputReport.State = deviceContext->State;
    WdfWaitLockRelease(deviceContext->StateLock);

    RtlCopyMemory(packet.reportBuffer, &inputReport, reportSize);

    WdfRequestSetInformation(Request, reportSize);
    return status;
}

NTSTATUS
GetStringId(
    _In_  WDFREQUEST        Request,
    _Out_ ULONG            *StringId,
    _Out_ ULONG            *LanguageId
    )
/*++

Routine Description:

    Decodes the string id or index carried by IOCTL_HID_GET_STRING and
    IOCTL_HID_GET_INDEXED_STRING.

Arguments:

    Request - A handle to a framework request object.

    StringId - Receives the string id or index.

    LanguageId - Receives the language id.

Return Value:

    NTSTATUS

--*/
{
    NTSTATUS                status;
    ULONG                   inputValue;
    WDFMEMORY               inputMemory;
    size_t                  inputBufferLength;
    PVOID                   inputBuffer;

    //
    // mshidumdf.sys passes the string id through the input buffer, correctly
    // adjusted for each IOCTL's buffer type.
    //
    status = WdfRequestRetrieveInputMemory(Request, &inputMemory);
    if (!NT_SUCCESS(status)) {
        KdPrint(("WdfRequestRetrieveInputMemory failed 0x%x\n", status));
        return status;
    }
    inputBuffer = WdfMemoryGetBuffer(inputMemory, &inputBufferLength);

    if (inputBufferLength < sizeof(ULONG)) {
        status = STATUS_INVALID_BUFFER_SIZE;
        KdPrint(("GetStringId: invalid input buffer. size %d, expect %d\n",
                            (int)inputBufferLength, (int)sizeof(ULONG)));
        return status;
    }

    inputValue = (*(PULONG)inputBuffer);

    *StringId   = (inputValue & 0x0ffff);
    *LanguageId = (inputValue >> 16);

    return status;
}

NTSTATUS
GetString(
    _In_  PQUEUE_CONTEXT    QueueContext,
    _In_  WDFREQUEST        Request
    )
/*++

Routine Description:

    Handles IOCTL_HID_GET_STRING.

Arguments:

    QueueContext - The object context associated with the queue.

    Request - A handle to a framework request object.

Return Value:

    NTSTATUS

--*/
{
    NTSTATUS                status;
    HRESULT                 hr;
    ULONG                   languageId, stringId;
    size_t                  stringCch;
    PCWSTR                  string;

    status = GetStringId(Request, &stringId, &languageId);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    UNREFERENCED_PARAMETER(languageId);

    switch (stringId) {
    case HID_STRING_ID_IMANUFACTURER:
        string = NimbusManufacturerForProfile(QueueContext->DeviceContext->HidProfile);
        break;
    case HID_STRING_ID_IPRODUCT:
        string = NimbusProductForProfile(QueueContext->DeviceContext->HidProfile);
        break;
    case HID_STRING_ID_ISERIALNUMBER:
        //
        // The serial number carries the player slot, so it is per device.
        //
        string = QueueContext->DeviceContext->SerialNumber;
        break;
    default:
        status = STATUS_INVALID_PARAMETER;
        KdPrint(("GetString: unknown string id %d\n", stringId));
        return status;
    }

    hr = StringCchLengthW(string, NIMBUS_GAMEPAD_MAX_STRING_CCH, &stringCch);
    if (FAILED(hr)) {
        return STATUS_UNSUCCESSFUL;
    }

    //
    // hidclass expects the null terminator to be included in the copied length.
    //
    return RequestCopyFromBuffer(Request,
                            (PVOID)string,
                            (stringCch + 1) * sizeof(WCHAR));
}

NTSTATUS
GetIndexedString(
    _In_  PQUEUE_CONTEXT    QueueContext,
    _In_  WDFREQUEST        Request
    )
/*++

Routine Description:

    Handles IOCTL_HID_GET_INDEXED_STRING.

Arguments:

    QueueContext - The object context associated with the queue.

    Request - A handle to a framework request object.

Return Value:

    NTSTATUS

--*/
{
    NTSTATUS                status;
    ULONG                   languageId, stringIndex;

    status = GetStringId(Request, &stringIndex, &languageId);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    UNREFERENCED_PARAMETER(languageId);

    if (stringIndex != NIMBUS_GAMEPAD_DEVICE_STRING_INDEX) {
        status = STATUS_INVALID_PARAMETER;
        KdPrint(("GetIndexedString: unknown string index %d\n", stringIndex));
        return status;
    }

    switch (QueueContext->DeviceContext->HidProfile) {
    case NIMBUS_HID_PROFILE_DUALSENSE:
        return RequestCopyFromBuffer(Request,
                            (PVOID)NIMBUS_DUALSENSE_DEVICE_STRING,
                            sizeof(NIMBUS_DUALSENSE_DEVICE_STRING));
    case NIMBUS_HID_PROFILE_DUALSHOCK4:
        return RequestCopyFromBuffer(Request,
                            (PVOID)NIMBUS_DS4_DEVICE_STRING,
                            sizeof(NIMBUS_DS4_DEVICE_STRING));
    case NIMBUS_HID_PROFILE_XBOX:
        return RequestCopyFromBuffer(Request,
                            (PVOID)NIMBUS_XBOX_DEVICE_STRING,
                            sizeof(NIMBUS_XBOX_DEVICE_STRING));
    default:
        return RequestCopyFromBuffer(Request,
                            (PVOID)NIMBUS_GAMEPAD_DEVICE_STRING,
                            sizeof(NIMBUS_GAMEPAD_DEVICE_STRING));
    }
}

//
// HID minidriver IOCTLs use HID_XFER_PACKET, which contains an embedded pointer:
//
//   typedef struct _HID_XFER_PACKET {
//     PUCHAR reportBuffer;
//     ULONG  reportBufferLen;
//     UCHAR  reportId;
//   } HID_XFER_PACKET, *PHID_XFER_PACKET;
//
// UMDF cannot marshal embedded pointers between processes, so mshidumdf.sys
// converts those IRPs into IOCTL_UMDF_HID_Xxxx requests where the report buffer
// and the report id arrive as two separate buffers. The two helpers below undo
// that split.
//

NTSTATUS
RequestGetHidXferPacket_ToReadFromDevice(
    _In_  WDFREQUEST        Request,
    _Out_ HID_XFER_PACKET  *Packet
    )
/*++

Routine Description:

    Rebuilds a HID_XFER_PACKET for a request the driver writes to, taking the
    report id from the input buffer and the report buffer from the output buffer.

Arguments:

    Request - A handle to a framework request object.

    Packet - Receives the reconstructed transfer packet.

Return Value:

    NTSTATUS

--*/
{
    NTSTATUS                status;
    WDFMEMORY               inputMemory;
    WDFMEMORY               outputMemory;
    size_t                  inputBufferLength;
    size_t                  outputBufferLength;
    PVOID                   inputBuffer;
    PVOID                   outputBuffer;

    status = WdfRequestRetrieveInputMemory(Request, &inputMemory);
    if (!NT_SUCCESS(status)) {
        KdPrint(("WdfRequestRetrieveInputMemory failed 0x%x\n", status));
        return status;
    }
    inputBuffer = WdfMemoryGetBuffer(inputMemory, &inputBufferLength);

    if (inputBufferLength < sizeof(UCHAR)) {
        status = STATUS_INVALID_BUFFER_SIZE;
        KdPrint(("WdfRequestRetrieveInputMemory: invalid input buffer. size %d, expect %d\n",
                            (int)inputBufferLength, (int)sizeof(UCHAR)));
        return status;
    }

    Packet->reportId        = *(PUCHAR)inputBuffer;

    status = WdfRequestRetrieveOutputMemory(Request, &outputMemory);
    if (!NT_SUCCESS(status)) {
        KdPrint(("WdfRequestRetrieveOutputMemory failed 0x%x\n", status));
        return status;
    }

    outputBuffer = WdfMemoryGetBuffer(outputMemory, &outputBufferLength);

    Packet->reportBuffer    = (PUCHAR) outputBuffer;
    Packet->reportBufferLen = (ULONG)  outputBufferLength;

    return status;
}

NTSTATUS
RequestGetHidXferPacket_ToWriteToDevice(
    _In_  WDFREQUEST        Request,
    _Out_ HID_XFER_PACKET  *Packet
    )
/*++

Routine Description:

    Rebuilds a HID_XFER_PACKET for a request the driver reads from. The report id
    arrives in the output buffer's length rather than its contents, because the
    driver has no read access to an output buffer.

Arguments:

    Request - A handle to a framework request object.

    Packet - Receives the reconstructed transfer packet.

Return Value:

    NTSTATUS

--*/
{
    NTSTATUS                status;
    WDFMEMORY               inputMemory;
    WDFMEMORY               outputMemory;
    size_t                  inputBufferLength;
    size_t                  outputBufferLength;
    PVOID                   inputBuffer;

    status = WdfRequestRetrieveOutputMemory(Request, &outputMemory);
    if (!NT_SUCCESS(status)) {
        KdPrint(("WdfRequestRetrieveOutputMemory failed 0x%x\n", status));
        return status;
    }
    WdfMemoryGetBuffer(outputMemory, &outputBufferLength);
    Packet->reportId        = (UCHAR) outputBufferLength;

    status = WdfRequestRetrieveInputMemory(Request, &inputMemory);
    if (!NT_SUCCESS(status)) {
        KdPrint(("WdfRequestRetrieveInputMemory failed 0x%x\n", status));
        return status;
    }
    inputBuffer = WdfMemoryGetBuffer(inputMemory, &inputBufferLength);

    Packet->reportBuffer    = (PUCHAR) inputBuffer;
    Packet->reportBufferLen = (ULONG)  inputBufferLength;

    return status;
}

NTSTATUS
ReadPlayerSlotFromRegistry(
    _In_  WDFDEVICE         Device,
    _Out_ ULONG            *PlayerSlot
    )
/*++

Routine Description:

    Reads the PlayerSlot value from this devnode's hardware key. The provisioning
    tool writes it when it creates the devnode; the INF seeds slot 0.

Arguments:

    Device - Handle to a framework device object.

    PlayerSlot - Receives the slot index, or 0 if it cannot be determined.

Return Value:

    NTSTATUS

--*/
{
    NTSTATUS                status;
    WDFKEY                  key = NULL;
    UNICODE_STRING          valueName;
    ULONG                   value = 0;

    *PlayerSlot = 0;

    status = WdfDeviceOpenRegistryKey(Device,
                                  PLUGPLAY_REGKEY_DEVICE,
                                  KEY_READ,
                                  WDF_NO_OBJECT_ATTRIBUTES,
                                  &key);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    RtlInitUnicodeString(&valueName, NIMBUS_GAMEPAD_SLOT_VALUE_NAME);

    status = WdfRegistryQueryULong(key, &valueName, &value);
    if (NT_SUCCESS(status)) {
        if (value <= NIMBUS_GAMEPAD_MAX_PLAYER_SLOT) {
            *PlayerSlot = value;
        }
        else {
            status = STATUS_INVALID_PARAMETER;
            KdPrint(("PlayerSlot %d out of range\n", value));
        }
    }

    WdfRegistryClose(key);

    return status;
}

NTSTATUS
ReadHidProfileFromRegistry(
    _In_  WDFDEVICE         Device,
    _Out_ ULONG            *HidProfile
    )
{
    NTSTATUS                status;
    WDFKEY                  key = NULL;
    UNICODE_STRING          valueName;
    ULONG                   value = 0;

    *HidProfile = NIMBUS_HID_PROFILE_GENERIC;

    status = WdfDeviceOpenRegistryKey(Device,
                                  PLUGPLAY_REGKEY_DEVICE,
                                  KEY_READ,
                                  WDF_NO_OBJECT_ATTRIBUTES,
                                  &key);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    RtlInitUnicodeString(&valueName, NIMBUS_GAMEPAD_PROFILE_VALUE_NAME);
    status = WdfRegistryQueryULong(key, &valueName, &value);
    if (NT_SUCCESS(status)) {
        if (value == NIMBUS_HID_PROFILE_GENERIC ||
            value == NIMBUS_HID_PROFILE_DUALSENSE ||
            value == NIMBUS_HID_PROFILE_DUALSHOCK4 ||
            value == NIMBUS_HID_PROFILE_XBOX) {
            *HidProfile = value;
        }
        else {
            status = STATUS_INVALID_PARAMETER;
            KdPrint(("HidProfile %d out of range\n", value));
        }
    }

    WdfRegistryClose(key);
    return status;
}

/*++

NimbusPlay dynamic virtual gamepad VHF control protocol.

This header is shared by the KMDF/VHF source driver and the Windows stream
service. The service can request only one of the closed controller profiles
below, submit a fixed-size input report, or destroy the slot. It cannot supply
an arbitrary HID descriptor, VID/PID, or report length.

The driver associates every virtual controller with the WDF file object that
created it and synchronously deletes those VHF devices when that control
handle closes. That is the stale-controller safety boundary.

--*/

#ifndef NIMBUS_GAMEPAD_VHF_PROTOCOL_H
#define NIMBUS_GAMEPAD_VHF_PROTOCOL_H

#ifdef _KERNEL_MODE
#include <ntddk.h>
#else
#include <windows.h>
#include <winioctl.h>
#endif

// {3F4A1C22-8E7B-4C9D-9D2F-6A571E0B4301}
static const GUID GUID_DEVINTERFACE_NIMBUS_GAMEPAD_VHF =
{ 0x3f4a1c22, 0x8e7b, 0x4c9d, { 0x9d, 0x2f, 0x6a, 0x57, 0x1e, 0x0b, 0x43, 0x01 } };

#define NIMBUS_GAMEPAD_VHF_PROTOCOL_VERSION       1u
#define NIMBUS_GAMEPAD_VHF_MAX_SLOTS               4u
#define NIMBUS_GAMEPAD_VHF_MAX_REPORT_BYTES        64u
#define NIMBUS_GAMEPAD_VHF_INPUT_REPORT_ID         0x01u

typedef enum _NIMBUS_GAMEPAD_VHF_PROFILE
{
    NimbusGamepadVhfProfileInvalid   = 0,
    NimbusGamepadVhfProfileXbox      = 1,
    NimbusGamepadVhfProfileDualShock4 = 2,
    NimbusGamepadVhfProfileDualSense = 3
} NIMBUS_GAMEPAD_VHF_PROFILE;

typedef struct _NIMBUS_GAMEPAD_VHF_SLOT_REQUEST
{
    ULONG Version;
    UCHAR Slot;
    UCHAR Profile;
    USHORT Reserved;
} NIMBUS_GAMEPAD_VHF_SLOT_REQUEST, *PNIMBUS_GAMEPAD_VHF_SLOT_REQUEST;

typedef struct _NIMBUS_GAMEPAD_VHF_SUBMIT_REQUEST
{
    ULONG Version;
    UCHAR Slot;
    UCHAR Profile;
    USHORT ReportLength;
    UCHAR Report[NIMBUS_GAMEPAD_VHF_MAX_REPORT_BYTES];
} NIMBUS_GAMEPAD_VHF_SUBMIT_REQUEST, *PNIMBUS_GAMEPAD_VHF_SUBMIT_REQUEST;

#define NIMBUS_GAMEPAD_VHF_IOCTL_BASE              0x900u
#define IOCTL_NIMBUS_GAMEPAD_VHF_CREATE \
    CTL_CODE(FILE_DEVICE_UNKNOWN, NIMBUS_GAMEPAD_VHF_IOCTL_BASE + 0x01, \
             METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_NIMBUS_GAMEPAD_VHF_DESTROY \
    CTL_CODE(FILE_DEVICE_UNKNOWN, NIMBUS_GAMEPAD_VHF_IOCTL_BASE + 0x02, \
             METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_NIMBUS_GAMEPAD_VHF_SUBMIT \
    CTL_CODE(FILE_DEVICE_UNKNOWN, NIMBUS_GAMEPAD_VHF_IOCTL_BASE + 0x03, \
             METHOD_BUFFERED, FILE_WRITE_DATA)

#endif /* NIMBUS_GAMEPAD_VHF_PROTOCOL_H */

/*++

Copyright (c) NimbusPlay. All rights reserved.

Module Name:

    Device.h

Abstract:

    Device and queue context definitions, plus the report-handling surface of the
    Nimbuzz virtual game pad HID minidriver.

Environment:

    User mode (UMDF 2)

--*/

#pragma once

#include "Driver.h"

typedef struct _DEVICE_CONTEXT
{
    WDFDEVICE               Device;
    WDFQUEUE                DefaultQueue;
    WDFQUEUE                ManualQueue;

    //
    // State is written by the host through the control collection's output
    // report and read by the input report paths. The default queue dispatches in
    // parallel, so every access is taken under StateLock.
    //
    WDFWAITLOCK             StateLock;
    ULONG                   HidProfile;
    NIMBUS_GAMEPAD_STATE    State;
    // Shared 64-byte console HID buffer for DualSense and DualShock 4 profiles.
    NIMBUS_DUALSENSE_INPUT_REPORT DualSenseInput;

    HID_DEVICE_ATTRIBUTES   HidDeviceAttributes;
    HID_DESCRIPTOR          HidDescriptor;
    const HID_REPORT_DESCRIPTOR* ReportDescriptor;
    USHORT                  ReportDescriptorLength;

    ULONG                   PlayerSlot;
    WCHAR                   SerialNumber[NIMBUS_GAMEPAD_SERIAL_CCH];

} DEVICE_CONTEXT, *PDEVICE_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DEVICE_CONTEXT, GetDeviceContext);

typedef struct _QUEUE_CONTEXT
{
    WDFQUEUE                Queue;
    PDEVICE_CONTEXT         DeviceContext;

} QUEUE_CONTEXT, *PQUEUE_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(QUEUE_CONTEXT, GetQueueContext);

NTSTATUS
DeviceCreate(
    _Inout_ PWDFDEVICE_INIT DeviceInit
    );

NTSTATUS
QueueCreate(
    _In_  WDFDEVICE         Device,
    _Out_ WDFQUEUE          *Queue
    );

NTSTATUS
ManualQueueCreate(
    _In_  WDFDEVICE         Device,
    _Out_ WDFQUEUE          *Queue
    );

NTSTATUS
ReadReport(
    _In_  PQUEUE_CONTEXT    QueueContext,
    _In_  WDFREQUEST        Request,
    _Always_(_Out_)
          BOOLEAN*          CompleteRequest
    );

NTSTATUS
SetOutputReport(
    _In_  PQUEUE_CONTEXT    QueueContext,
    _In_  WDFREQUEST        Request
    );

NTSTATUS
GetInputReport(
    _In_  PQUEUE_CONTEXT    QueueContext,
    _In_  WDFREQUEST        Request
    );

NTSTATUS
GetString(
    _In_  PQUEUE_CONTEXT    QueueContext,
    _In_  WDFREQUEST        Request
    );

NTSTATUS
GetIndexedString(
    _In_  PQUEUE_CONTEXT    QueueContext,
    _In_  WDFREQUEST        Request
    );

NTSTATUS
GetStringId(
    _In_  WDFREQUEST        Request,
    _Out_ ULONG            *StringId,
    _Out_ ULONG            *LanguageId
    );

VOID
CompletePendingReadReports(
    _In_  PDEVICE_CONTEXT   DeviceContext
    );

NTSTATUS
RequestCopyFromBuffer(
    _In_  WDFREQUEST        Request,
    _In_  PVOID             SourceBuffer,
    _When_(NumBytesToCopyFrom == 0, __drv_reportError(NumBytesToCopyFrom cannot be zero))
    _In_  size_t            NumBytesToCopyFrom
    );

NTSTATUS
RequestGetHidXferPacket_ToReadFromDevice(
    _In_  WDFREQUEST        Request,
    _Out_ HID_XFER_PACKET  *Packet
    );

NTSTATUS
RequestGetHidXferPacket_ToWriteToDevice(
    _In_  WDFREQUEST        Request,
    _Out_ HID_XFER_PACKET  *Packet
    );

NTSTATUS
ReadPlayerSlotFromRegistry(
    _In_  WDFDEVICE         Device,
    _Out_ ULONG            *PlayerSlot
    );

NTSTATUS
ReadHidProfileFromRegistry(
    _In_  WDFDEVICE         Device,
    _Out_ ULONG            *HidProfile
    );

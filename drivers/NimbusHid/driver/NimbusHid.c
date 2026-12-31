/*++

NimbusStream Virtual HID Driver (KMDF + Virtual HID Framework / VHF).

Enterprise virtual keyboard + mouse for cloud gaming. Implemented 1:1 against
the Microsoft Virtual HID Framework (vhf.h) and the windows-driver-samples
vhidmini2 KMDF pattern (vendored under ../reference/vhidmini2). VHF is the
Microsoft-blessed way to author a source-side virtual HID device: the driver
hands VHF a HID report descriptor and then pumps HID input reports into the
system via VhfReadReportSubmit, so the OS sees a genuine hardware HID keyboard
and mouse — delivered across ALL sessions and ahead of the desktop/session
layer (unlike user-mode SendInput).

User mode (NimbusStreamServer -> NimbusHidClient) opens the WDF control device
interface (GUID_DEVINTERFACE_NIMBUS_HID) and sends desired input state via
IOCTL_NIMBUS_HID_SUBMIT_INPUT. This driver validates the report (by report ID)
and forwards it verbatim to VhfReadReportSubmit.

References (verified, vendored locally):
  - vhf.h (VhfCreate/VhfStart/VhfReadReportSubmit/VHF_CONFIG) — Windows SDK shared\vhf.h
  - vhidmini2 (KMDF DriverEntry/EvtDeviceAdd/queue shape) — ../reference/vhidmini2
  - HID report descriptor — ../inc/NimbusHidDescriptors.h (Waratah keyboard.wara + mouse.wara)

Environment: Kernel mode (KMDF). Build with the WDK (KMDF + vhfkm.lib). ASCII only.

MIT License — Copyright (c) 2025 NimbusPlay
--*/

#include <ntddk.h>
#include <wdf.h>
#include <vhf.h>

#include "../inc/NimbusHidProtocol.h"
#include "../inc/NimbusHidDescriptors.h"

//
// Device context.
//
typedef struct _NIMBUS_HID_CONTEXT
{
    WDFDEVICE   Device;
    VHFHANDLE   VhfHandle;     // Virtual HID Framework device handle
    BOOLEAN     VhfStarted;
} NIMBUS_HID_CONTEXT, *PNIMBUS_HID_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(NIMBUS_HID_CONTEXT, GetNimbusHidContext)

DRIVER_INITIALIZE                   DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD           NimbusHidEvtDeviceAdd;
EVT_WDF_DEVICE_CONTEXT_CLEANUP      NimbusHidEvtDeviceCleanup;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL  NimbusHidEvtIoDeviceControl;

// VHF asks us to handle HID requests it cannot answer from the descriptor
// (GetFeature/SetFeature/output reports). For a keyboard+mouse source device
// we accept output (LED) reports and otherwise complete success.
EVT_VHF_ASYNC_OPERATION             NimbusHidEvtVhfAsyncOperation;

#ifdef ALLOC_PRAGMA
#pragma alloc_text(INIT, DriverEntry)
#pragma alloc_text(PAGE, NimbusHidEvtDeviceAdd)
#endif

NTSTATUS
DriverEntry(
    _In_ PDRIVER_OBJECT  DriverObject,
    _In_ PUNICODE_STRING RegistryPath
    )
{
    WDF_DRIVER_CONFIG config;
    NTSTATUS          status;

    WDF_DRIVER_CONFIG_INIT(&config, NimbusHidEvtDeviceAdd);

    status = WdfDriverCreate(DriverObject,
                             RegistryPath,
                             WDF_NO_OBJECT_ATTRIBUTES,
                             &config,
                             WDF_NO_HANDLE);
    if (!NT_SUCCESS(status)) {
        KdPrint(("NimbusHid: WdfDriverCreate failed 0x%x\n", status));
    }
    return status;
}

//
// Create the control I/O queue that receives IOCTL_NIMBUS_HID_SUBMIT_INPUT.
//
static NTSTATUS
NimbusHidQueueCreate(
    _In_ WDFDEVICE Device
    )
{
    WDF_IO_QUEUE_CONFIG queueConfig;
    WDFQUEUE            queue;

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queueConfig, WdfIoQueueDispatchParallel);
    queueConfig.EvtIoDeviceControl = NimbusHidEvtIoDeviceControl;

    return WdfIoQueueCreate(Device, &queueConfig, WDF_NO_OBJECT_ATTRIBUTES, &queue);
}

//
// Create + start the VHF virtual HID device using our combined keyboard+mouse
// report descriptor.
//
static NTSTATUS
NimbusHidVhfCreate(
    _In_ PNIMBUS_HID_CONTEXT Ctx
    )
{
    VHF_CONFIG vhfConfig;
    NTSTATUS   status;

    VHF_CONFIG_INIT(&vhfConfig,
                    WdfDeviceWdmGetDeviceObject(Ctx->Device),
                    (USHORT)sizeof(g_NimbusHidReportDescriptor),
                    (PUCHAR)g_NimbusHidReportDescriptor);

    // Identity (matches NimbusHidProtocol.h).
    vhfConfig.VendorID         = NIMBUS_HID_VID;
    vhfConfig.ProductID        = NIMBUS_HID_PID;
    vhfConfig.VersionNumber    = NIMBUS_HID_VERSION;
    vhfConfig.VhfClientContext = Ctx;

    // Handle host->device operations (output/LED + feature) asynchronously.
    vhfConfig.OperationContextSize       = 0;
    vhfConfig.EvtVhfAsyncOperationGetFeature   = NULL;
    vhfConfig.EvtVhfAsyncOperationSetFeature   = NULL;
    vhfConfig.EvtVhfAsyncOperationWriteReport  = NimbusHidEvtVhfAsyncOperation;

    status = VhfCreate(&vhfConfig, &Ctx->VhfHandle);
    if (!NT_SUCCESS(status)) {
        KdPrint(("NimbusHid: VhfCreate failed 0x%x\n", status));
        return status;
    }

    status = VhfStart(Ctx->VhfHandle);
    if (!NT_SUCCESS(status)) {
        KdPrint(("NimbusHid: VhfStart failed 0x%x\n", status));
        VhfDelete(Ctx->VhfHandle, FALSE);
        Ctx->VhfHandle = NULL;
        return status;
    }

    Ctx->VhfStarted = TRUE;
    return STATUS_SUCCESS;
}

NTSTATUS
NimbusHidEvtDeviceAdd(
    _In_    WDFDRIVER       Driver,
    _Inout_ PWDFDEVICE_INIT DeviceInit
    )
{
    NTSTATUS               status;
    WDF_OBJECT_ATTRIBUTES  attributes;
    WDFDEVICE              device;
    PNIMBUS_HID_CONTEXT    ctx;

    UNREFERENCED_PARAMETER(Driver);
    PAGED_CODE();

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, NIMBUS_HID_CONTEXT);
    attributes.EvtCleanupCallback = NimbusHidEvtDeviceCleanup;

    status = WdfDeviceCreate(&DeviceInit, &attributes, &device);
    if (!NT_SUCCESS(status)) {
        KdPrint(("NimbusHid: WdfDeviceCreate failed 0x%x\n", status));
        return status;
    }

    ctx = GetNimbusHidContext(device);
    ctx->Device = device;

    // Expose the control device interface for the user-mode client.
    status = WdfDeviceCreateDeviceInterface(device, &GUID_DEVINTERFACE_NIMBUS_HID, NULL);
    if (!NT_SUCCESS(status)) {
        KdPrint(("NimbusHid: WdfDeviceCreateDeviceInterface failed 0x%x\n", status));
        return status;
    }

    status = NimbusHidQueueCreate(device);
    if (!NT_SUCCESS(status)) {
        KdPrint(("NimbusHid: queue create failed 0x%x\n", status));
        return status;
    }

    // Create + start the virtual HID device.
    status = NimbusHidVhfCreate(ctx);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    KdPrint(("NimbusHid: device added, VHF keyboard+mouse online\n"));
    return STATUS_SUCCESS;
}

VOID
NimbusHidEvtDeviceCleanup(
    _In_ WDFOBJECT Object
    )
{
    PNIMBUS_HID_CONTEXT ctx = GetNimbusHidContext((WDFDEVICE)Object);
    if (ctx->VhfHandle != NULL) {
        VhfDelete(ctx->VhfHandle, TRUE);
        ctx->VhfHandle = NULL;
        ctx->VhfStarted = FALSE;
    }
}

//
// VHF write-report (host -> device): LED/output reports for the keyboard.
// We accept and complete; the LED state is informational for a source device.
//
VOID
NimbusHidEvtVhfAsyncOperation(
    _In_ PVOID      VhfClientContext,
    _In_ VHFOPERATIONHANDLE VhfOperationHandle,
    _In_ PVOID      VhfOperationContext,
    _In_ PHID_XFER_PACKET HidTransferPacket
    )
{
    UNREFERENCED_PARAMETER(VhfClientContext);
    UNREFERENCED_PARAMETER(VhfOperationContext);
    UNREFERENCED_PARAMETER(HidTransferPacket);
    VhfAsyncOperationComplete(VhfOperationHandle, STATUS_SUCCESS);
}

//
// IOCTL handler: receive one input report from user mode and inject it via VHF.
//
VOID
NimbusHidEvtIoDeviceControl(
    _In_ WDFQUEUE   Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t     OutputBufferLength,
    _In_ size_t     InputBufferLength,
    _In_ ULONG      IoControlCode
    )
{
    NTSTATUS            status = STATUS_INVALID_DEVICE_REQUEST;
    PNIMBUS_HID_CONTEXT ctx;
    PVOID               inBuf = NULL;
    size_t              inLen = 0;
    UCHAR               reportId;
    size_t              expected = 0;

    UNREFERENCED_PARAMETER(OutputBufferLength);

    ctx = GetNimbusHidContext(WdfIoQueueGetDevice(Queue));

    if (IoControlCode != IOCTL_NIMBUS_HID_SUBMIT_INPUT) {
        WdfRequestComplete(Request, STATUS_INVALID_DEVICE_REQUEST);
        return;
    }

    if (!ctx->VhfStarted || ctx->VhfHandle == NULL) {
        WdfRequestComplete(Request, STATUS_DEVICE_NOT_READY);
        return;
    }

    // The input buffer is the raw HID input report (including report ID byte).
    status = WdfRequestRetrieveInputBuffer(Request, 2, &inBuf, &inLen);
    if (!NT_SUCCESS(status)) {
        WdfRequestComplete(Request, status);
        return;
    }

    reportId = ((PUCHAR)inBuf)[0];
    if (reportId == NIMBUS_HID_REPORT_ID_KEYBOARD) {
        expected = sizeof(NIMBUS_HID_KEYBOARD_REPORT);
    } else if (reportId == NIMBUS_HID_REPORT_ID_MOUSE) {
        expected = sizeof(NIMBUS_HID_MOUSE_REPORT);
    } else {
        WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
        return;
    }

    if (inLen < expected || InputBufferLength < expected) {
        WdfRequestComplete(Request, STATUS_BUFFER_TOO_SMALL);
        return;
    }

    // Submit the report to the system via VHF. Per vhf.h, VhfReadReportSubmit
    // takes a HID_XFER_PACKET: reportId + reportBuffer (full report bytes,
    // including the leading report-ID byte) + reportBufferLen.
    {
        HID_XFER_PACKET packet;
        packet.reportId        = reportId;
        packet.reportBuffer    = (PUCHAR)inBuf;
        packet.reportBufferLen = (ULONG)expected;
        status = VhfReadReportSubmit(ctx->VhfHandle, &packet);
    }

    WdfRequestComplete(Request, status);
}

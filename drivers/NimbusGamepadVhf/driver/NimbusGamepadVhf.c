/*++

NimbusGamepadVhf — KMDF/VHF dynamic controller source driver.

The root source device exposes a restricted control interface. A LocalSystem
stream service creates a closed Xbox, DualShock 4, or DualSense profile for a
player slot, submits fixed input reports, and destroys it on release. VHF
creates/removes the guest-visible HID PDO; WDF file cleanup removes every
target owned by a crashed or disconnected control client.

--*/

#include <ntddk.h>
#include <ntstrsafe.h>
#include <wdf.h>
#include <vhf.h>

#include "../inc/NimbusGamepadVhfProtocol.h"
#include "../inc/NimbusGamepadVhfDescriptors.h"

typedef struct _NIMBUS_GAMEPAD_VHF_SLOT
{
    VHFHANDLE VhfHandle;
    WDFFILEOBJECT OwnerFile;
    UCHAR Profile;
    BOOLEAN Started;
    WCHAR InstanceId[48];
    GUID ContainerId;
} NIMBUS_GAMEPAD_VHF_SLOT, *PNIMBUS_GAMEPAD_VHF_SLOT;

typedef struct _NIMBUS_GAMEPAD_VHF_CONTEXT
{
    WDFDEVICE Device;
    WDFWAITLOCK Lock;
    NIMBUS_GAMEPAD_VHF_SLOT Slots[NIMBUS_GAMEPAD_VHF_MAX_SLOTS];
} NIMBUS_GAMEPAD_VHF_CONTEXT, *PNIMBUS_GAMEPAD_VHF_CONTEXT;

typedef struct _NIMBUS_GAMEPAD_VHF_FILE_CONTEXT
{
    ULONG Reserved;
} NIMBUS_GAMEPAD_VHF_FILE_CONTEXT, *PNIMBUS_GAMEPAD_VHF_FILE_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(
    NIMBUS_GAMEPAD_VHF_CONTEXT, GetNimbusGamepadVhfContext)
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(
    NIMBUS_GAMEPAD_VHF_FILE_CONTEXT, GetNimbusGamepadVhfFileContext)

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD NimbusGamepadVhfEvtDeviceAdd;
EVT_WDF_DEVICE_CONTEXT_CLEANUP NimbusGamepadVhfEvtDeviceCleanup;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL NimbusGamepadVhfEvtIoDeviceControl;
EVT_WDF_DEVICE_FILE_CREATE NimbusGamepadVhfEvtFileCreate;
EVT_WDF_FILE_CLEANUP NimbusGamepadVhfEvtFileCleanup;

#ifdef ALLOC_PRAGMA
#pragma alloc_text(INIT, DriverEntry)
#pragma alloc_text(PAGE, NimbusGamepadVhfEvtDeviceAdd)
#pragma alloc_text(PAGE, NimbusGamepadVhfEvtFileCleanup)
#endif

static
BOOLEAN
NimbusGamepadVhfProfileInfo(
    _In_ UCHAR Profile,
    _Out_ PUSHORT VendorId,
    _Out_ PUSHORT ProductId,
    _Out_ PUSHORT ReportBytes,
    _Out_ PUCHAR* ReportDescriptor,
    _Out_ PUSHORT ReportDescriptorBytes
    )
{
    if (!VendorId || !ProductId || !ReportBytes ||
        !ReportDescriptor || !ReportDescriptorBytes)
    {
        return FALSE;
    }

    switch (Profile)
    {
    case NimbusGamepadVhfProfileXbox:
        *VendorId = NIMBUS_GAMEPAD_VHF_XBOX_VID;
        *ProductId = NIMBUS_GAMEPAD_VHF_XBOX_PID;
        *ReportBytes = NIMBUS_GAMEPAD_VHF_XBOX_REPORT_BYTES;
        *ReportDescriptor = (PUCHAR)g_NimbusGamepadVhfXboxDescriptor;
        *ReportDescriptorBytes =
            (USHORT)sizeof(g_NimbusGamepadVhfXboxDescriptor);
        return TRUE;

    case NimbusGamepadVhfProfileDualShock4:
        *VendorId = NIMBUS_GAMEPAD_VHF_DS4_VID;
        *ProductId = NIMBUS_GAMEPAD_VHF_DS4_PID;
        *ReportBytes = NIMBUS_GAMEPAD_VHF_DS4_REPORT_BYTES;
        *ReportDescriptor = (PUCHAR)g_NimbusGamepadVhfDs4Descriptor;
        *ReportDescriptorBytes =
            (USHORT)sizeof(g_NimbusGamepadVhfDs4Descriptor);
        return TRUE;

    case NimbusGamepadVhfProfileDualSense:
        *VendorId = NIMBUS_GAMEPAD_VHF_DUALSENSE_VID;
        *ProductId = NIMBUS_GAMEPAD_VHF_DUALSENSE_PID;
        *ReportBytes = NIMBUS_GAMEPAD_VHF_DUALSENSE_REPORT_BYTES;
        *ReportDescriptor = (PUCHAR)g_NimbusGamepadVhfDualSenseDescriptor;
        *ReportDescriptorBytes =
            (USHORT)sizeof(g_NimbusGamepadVhfDualSenseDescriptor);
        return TRUE;

    default:
        return FALSE;
    }
}

static
VOID
NimbusGamepadVhfDeleteSlotLocked(
    _Inout_ PNIMBUS_GAMEPAD_VHF_SLOT Slot
    )
{
    VHFHANDLE handle;

    if (!Slot)
        return;

    // No new submissions can cross the device lock after these fields clear.
    handle = Slot->VhfHandle;
    Slot->VhfHandle = NULL;
    Slot->OwnerFile = NULL;
    Slot->Profile = NimbusGamepadVhfProfileInvalid;
    Slot->Started = FALSE;
    RtlZeroMemory(Slot->InstanceId, sizeof(Slot->InstanceId));
    RtlZeroMemory(&Slot->ContainerId, sizeof(Slot->ContainerId));

    if (handle != NULL)
    {
        // VhfDelete(TRUE) is the documented synchronous, PASSIVE_LEVEL cleanup
        // path. It reports the HID child missing before this function returns.
        VhfDelete(handle, TRUE);
    }
}

static
NTSTATUS
NimbusGamepadVhfCreateSlotLocked(
    _In_ PNIMBUS_GAMEPAD_VHF_CONTEXT Context,
    _In_ WDFFILEOBJECT OwnerFile,
    _In_ UCHAR SlotIndex,
    _In_ UCHAR Profile
    )
{
    VHF_CONFIG config;
    PNIMBUS_GAMEPAD_VHF_SLOT slot;
    NTSTATUS status;
    USHORT vendorId;
    USHORT productId;
    USHORT reportBytes;
    USHORT descriptorBytes;
    PUCHAR descriptor;
    NTSTATUS formatStatus;

    if (!Context || !OwnerFile || SlotIndex >= NIMBUS_GAMEPAD_VHF_MAX_SLOTS)
        return STATUS_INVALID_PARAMETER;
    if (!NimbusGamepadVhfProfileInfo(Profile, &vendorId, &productId,
                                     &reportBytes, &descriptor,
                                     &descriptorBytes))
    {
        return STATUS_INVALID_PARAMETER;
    }

    UNREFERENCED_PARAMETER(reportBytes);
    slot = &Context->Slots[SlotIndex];
    if (slot->VhfHandle != NULL)
    {
        if (slot->OwnerFile == OwnerFile && slot->Profile == Profile)
            return STATUS_SUCCESS; // idempotent retry by this control client
        return STATUS_DEVICE_BUSY;
    }

    formatStatus = RtlStringCchPrintfW(
        slot->InstanceId, RTL_NUMBER_OF(slot->InstanceId),
        L"NIMBUZZ-GAMEPAD-%u-%u",
        (ULONG)Profile, (ULONG)SlotIndex);
    if (!NT_SUCCESS(formatStatus))
        return STATUS_INVALID_PARAMETER;

    // Per profile/slot ContainerID prevents Windows from grouping a new
    // controller with an old, unplugged device instance.
    slot->ContainerId.Data1 = 0x4E425647u; // "NBVG"
    slot->ContainerId.Data2 = 0x504Cu;     // "PL"
    slot->ContainerId.Data3 = 0x1000u | Profile;
    slot->ContainerId.Data4[0] = 0xA1;
    slot->ContainerId.Data4[1] = 0x3C;
    slot->ContainerId.Data4[2] = SlotIndex;
    slot->ContainerId.Data4[3] = Profile;
    slot->ContainerId.Data4[4] = 0x4E;
    slot->ContainerId.Data4[5] = 0x42;
    slot->ContainerId.Data4[6] = 0x56;
    slot->ContainerId.Data4[7] = 0x46;

    VHF_CONFIG_INIT(&config,
                    WdfDeviceWdmGetDeviceObject(Context->Device),
                    descriptorBytes,
                    descriptor);
    config.VendorID = vendorId;
    config.ProductID = productId;
    config.VersionNumber = NIMBUS_GAMEPAD_VHF_DEVICE_VERSION;
    config.ContainerID = slot->ContainerId;
    config.InstanceID = slot->InstanceId;
    config.InstanceIDLength = (USHORT)(
        (wcslen(slot->InstanceId) + 1) * sizeof(WCHAR));
    config.VhfClientContext = slot;

    status = VhfCreate(&config, &slot->VhfHandle);
    if (!NT_SUCCESS(status))
    {
        slot->VhfHandle = NULL;
        RtlZeroMemory(slot->InstanceId, sizeof(slot->InstanceId));
        RtlZeroMemory(&slot->ContainerId, sizeof(slot->ContainerId));
        return status;
    }

    status = VhfStart(slot->VhfHandle);
    if (!NT_SUCCESS(status))
    {
        VhfDelete(slot->VhfHandle, TRUE);
        slot->VhfHandle = NULL;
        RtlZeroMemory(slot->InstanceId, sizeof(slot->InstanceId));
        RtlZeroMemory(&slot->ContainerId, sizeof(slot->ContainerId));
        return status;
    }

    slot->OwnerFile = OwnerFile;
    slot->Profile = Profile;
    slot->Started = TRUE;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NimbusGamepadVhfSubmitLocked(
    _In_ PNIMBUS_GAMEPAD_VHF_CONTEXT Context,
    _In_ WDFFILEOBJECT OwnerFile,
    _In_ PNIMBUS_GAMEPAD_VHF_SUBMIT_REQUEST Request,
    _In_ size_t InputBytes
    )
{
    PNIMBUS_GAMEPAD_VHF_SLOT slot;
    USHORT vendorId;
    USHORT productId;
    USHORT expectedReportBytes;
    USHORT descriptorBytes;
    PUCHAR descriptor;
    HID_XFER_PACKET packet;

    if (!Context || !OwnerFile || !Request ||
        Request->Version != NIMBUS_GAMEPAD_VHF_PROTOCOL_VERSION ||
        Request->Slot >= NIMBUS_GAMEPAD_VHF_MAX_SLOTS ||
        Request->ReportLength > NIMBUS_GAMEPAD_VHF_MAX_REPORT_BYTES ||
        InputBytes != FIELD_OFFSET(NIMBUS_GAMEPAD_VHF_SUBMIT_REQUEST, Report) +
            Request->ReportLength)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (!NimbusGamepadVhfProfileInfo(Request->Profile, &vendorId, &productId,
                                     &expectedReportBytes, &descriptor,
                                     &descriptorBytes) ||
        Request->ReportLength != expectedReportBytes ||
        Request->Report[0] != NIMBUS_GAMEPAD_VHF_INPUT_REPORT_ID)
    {
        return STATUS_INVALID_PARAMETER;
    }

    UNREFERENCED_PARAMETER(vendorId);
    UNREFERENCED_PARAMETER(productId);
    UNREFERENCED_PARAMETER(descriptor);
    UNREFERENCED_PARAMETER(descriptorBytes);

    slot = &Context->Slots[Request->Slot];
    if (!slot->Started || slot->VhfHandle == NULL)
        return STATUS_DEVICE_NOT_READY;
    if (slot->OwnerFile != OwnerFile)
        return STATUS_ACCESS_DENIED;
    if (slot->Profile != Request->Profile)
        return STATUS_INVALID_DEVICE_STATE;

    packet.reportId = NIMBUS_GAMEPAD_VHF_INPUT_REPORT_ID;
    packet.reportBuffer = Request->Report;
    packet.reportBufferLen = Request->ReportLength;
    return VhfReadReportSubmit(slot->VhfHandle, &packet);
}

static
NTSTATUS
NimbusGamepadVhfQueueCreate(
    _In_ WDFDEVICE Device
    )
{
    WDF_IO_QUEUE_CONFIG queueConfig;
    WDF_OBJECT_ATTRIBUTES queueAttributes;
    WDFQUEUE queue;

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queueConfig, WdfIoQueueDispatchParallel);
    queueConfig.EvtIoDeviceControl = NimbusGamepadVhfEvtIoDeviceControl;

    WDF_OBJECT_ATTRIBUTES_INIT(&queueAttributes);
    queueAttributes.ParentObject = Device;
    queueAttributes.ExecutionLevel = WdfExecutionLevelPassive;
    queueAttributes.SynchronizationScope = WdfSynchronizationScopeNone;
    return WdfIoQueueCreate(Device, &queueConfig, &queueAttributes, &queue);
}

NTSTATUS
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath
    )
{
    WDF_DRIVER_CONFIG config;

    WDF_DRIVER_CONFIG_INIT(&config, NimbusGamepadVhfEvtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath,
                           WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
}

NTSTATUS
NimbusGamepadVhfEvtDeviceAdd(
    _In_ WDFDRIVER Driver,
    _Inout_ PWDFDEVICE_INIT DeviceInit
    )
{
    WDF_OBJECT_ATTRIBUTES deviceAttributes;
    WDF_OBJECT_ATTRIBUTES fileAttributes;
    WDF_FILEOBJECT_CONFIG fileConfig;
    WDF_OBJECT_ATTRIBUTES lockAttributes;
    WDFDEVICE device;
    PNIMBUS_GAMEPAD_VHF_CONTEXT context;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(Driver);
    PAGED_CODE();

    WDF_FILEOBJECT_CONFIG_INIT(
        &fileConfig,
        NimbusGamepadVhfEvtFileCreate,
        WDF_NO_EVENT_CALLBACK,
        NimbusGamepadVhfEvtFileCleanup);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(
        &fileAttributes, NIMBUS_GAMEPAD_VHF_FILE_CONTEXT);
    fileAttributes.SynchronizationScope = WdfSynchronizationScopeNone;
    fileAttributes.ExecutionLevel = WdfExecutionLevelPassive;
    WdfDeviceInitSetFileObjectConfig(DeviceInit, &fileConfig, &fileAttributes);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(
        &deviceAttributes, NIMBUS_GAMEPAD_VHF_CONTEXT);
    deviceAttributes.EvtCleanupCallback = NimbusGamepadVhfEvtDeviceCleanup;
    deviceAttributes.SynchronizationScope = WdfSynchronizationScopeNone;
    deviceAttributes.ExecutionLevel = WdfExecutionLevelPassive;
    status = WdfDeviceCreate(&DeviceInit, &deviceAttributes, &device);
    if (!NT_SUCCESS(status))
        return status;

    context = GetNimbusGamepadVhfContext(device);
    context->Device = device;

    WDF_OBJECT_ATTRIBUTES_INIT(&lockAttributes);
    lockAttributes.ParentObject = device;
    status = WdfWaitLockCreate(&lockAttributes, &context->Lock);
    if (!NT_SUCCESS(status))
        return status;

    status = WdfDeviceCreateDeviceInterface(
        device, &GUID_DEVINTERFACE_NIMBUS_GAMEPAD_VHF, NULL);
    if (!NT_SUCCESS(status))
        return status;

    return NimbusGamepadVhfQueueCreate(device);
}

VOID
NimbusGamepadVhfEvtDeviceCleanup(
    _In_ WDFOBJECT Object
    )
{
    PNIMBUS_GAMEPAD_VHF_CONTEXT context =
        GetNimbusGamepadVhfContext((WDFDEVICE)Object);
    ULONG slot;

    if (!context || context->Lock == NULL)
        return;

    WdfWaitLockAcquire(context->Lock, NULL);
    for (slot = 0; slot < NIMBUS_GAMEPAD_VHF_MAX_SLOTS; ++slot)
        NimbusGamepadVhfDeleteSlotLocked(&context->Slots[slot]);
    WdfWaitLockRelease(context->Lock);
}

VOID
NimbusGamepadVhfEvtFileCreate(
    _In_ WDFDEVICE Device,
    _In_ WDFREQUEST Request,
    _In_ WDFFILEOBJECT FileObject
    )
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(FileObject);
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

VOID
NimbusGamepadVhfEvtFileCleanup(
    _In_ WDFFILEOBJECT FileObject
    )
{
    WDFDEVICE device;
    PNIMBUS_GAMEPAD_VHF_CONTEXT context;
    ULONG slot;

    PAGED_CODE();
    if (FileObject == NULL)
        return;
    device = WdfFileObjectGetDevice(FileObject);
    if (device == NULL)
        return;
    context = GetNimbusGamepadVhfContext(device);
    if (!context || context->Lock == NULL)
        return;

    WdfWaitLockAcquire(context->Lock, NULL);
    for (slot = 0; slot < NIMBUS_GAMEPAD_VHF_MAX_SLOTS; ++slot)
    {
        if (context->Slots[slot].OwnerFile == FileObject)
            NimbusGamepadVhfDeleteSlotLocked(&context->Slots[slot]);
    }
    WdfWaitLockRelease(context->Lock);
}

VOID
NimbusGamepadVhfEvtIoDeviceControl(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputBufferLength,
    _In_ size_t InputBufferLength,
    _In_ ULONG IoControlCode
    )
{
    WDFDEVICE device = WdfIoQueueGetDevice(Queue);
    PNIMBUS_GAMEPAD_VHF_CONTEXT context = GetNimbusGamepadVhfContext(device);
    WDFFILEOBJECT owner = WdfRequestGetFileObject(Request);
    PVOID input = NULL;
    size_t inputBytes = 0;
    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;

    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(InputBufferLength);

    if (owner == NULL || context == NULL || context->Lock == NULL)
    {
        WdfRequestComplete(Request, STATUS_ACCESS_DENIED);
        return;
    }

    if (IoControlCode == IOCTL_NIMBUS_GAMEPAD_VHF_CREATE ||
        IoControlCode == IOCTL_NIMBUS_GAMEPAD_VHF_DESTROY)
    {
        PNIMBUS_GAMEPAD_VHF_SLOT_REQUEST slotRequest;
        status = WdfRequestRetrieveInputBuffer(
            Request, sizeof(NIMBUS_GAMEPAD_VHF_SLOT_REQUEST), &input, &inputBytes);
        if (!NT_SUCCESS(status) || inputBytes != sizeof(NIMBUS_GAMEPAD_VHF_SLOT_REQUEST))
        {
            WdfRequestComplete(Request, NT_SUCCESS(status)
                ? STATUS_INVALID_BUFFER_SIZE : status);
            return;
        }

        slotRequest = (PNIMBUS_GAMEPAD_VHF_SLOT_REQUEST)input;
        if (slotRequest->Version != NIMBUS_GAMEPAD_VHF_PROTOCOL_VERSION ||
            slotRequest->Reserved != 0 ||
            slotRequest->Slot >= NIMBUS_GAMEPAD_VHF_MAX_SLOTS ||
            slotRequest->Profile < NimbusGamepadVhfProfileXbox ||
            slotRequest->Profile > NimbusGamepadVhfProfileDualSense)
        {
            WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
            return;
        }

        WdfWaitLockAcquire(context->Lock, NULL);
        if (IoControlCode == IOCTL_NIMBUS_GAMEPAD_VHF_CREATE)
        {
            status = NimbusGamepadVhfCreateSlotLocked(
                context, owner, slotRequest->Slot, slotRequest->Profile);
        }
        else
        {
            PNIMBUS_GAMEPAD_VHF_SLOT slot = &context->Slots[slotRequest->Slot];
            if (slot->VhfHandle == NULL)
            {
                status = STATUS_SUCCESS; // idempotent disconnect
            }
            else if (slot->OwnerFile != owner)
            {
                status = STATUS_ACCESS_DENIED;
            }
            else if (slot->Profile != slotRequest->Profile)
            {
                status = STATUS_INVALID_DEVICE_STATE;
            }
            else
            {
                NimbusGamepadVhfDeleteSlotLocked(slot);
                status = STATUS_SUCCESS;
            }
        }
        WdfWaitLockRelease(context->Lock);
        WdfRequestComplete(Request, status);
        return;
    }

    if (IoControlCode == IOCTL_NIMBUS_GAMEPAD_VHF_SUBMIT)
    {
        status = WdfRequestRetrieveInputBuffer(
            Request,
            FIELD_OFFSET(NIMBUS_GAMEPAD_VHF_SUBMIT_REQUEST, Report),
            &input, &inputBytes);
        if (!NT_SUCCESS(status))
        {
            WdfRequestComplete(Request, status);
            return;
        }

        WdfWaitLockAcquire(context->Lock, NULL);
        status = NimbusGamepadVhfSubmitLocked(
            context, owner, (PNIMBUS_GAMEPAD_VHF_SUBMIT_REQUEST)input,
            inputBytes);
        WdfWaitLockRelease(context->Lock);
        WdfRequestComplete(Request, status);
        return;
    }

    WdfRequestComplete(Request, status);
}

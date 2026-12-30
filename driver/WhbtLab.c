#include "driver_lifecycle.h"
#include <wdf.h>

// Private interface for the root-enumerated lab device only.
static const GUID LabInterface = {0x14bd6cd7, 0xaa5f, 0x486f,
    {0xa3, 0x3c, 0x47, 0x99, 0x78, 0xb4, 0x32, 0x64}};

typedef struct LAB_CONTEXT {
    WDFSPINLOCK lock;
    WHBT_DEVICE state;
} LAB_CONTEXT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(LAB_CONTEXT, LabContext)

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD LabAdd;
EVT_WDF_DEVICE_D0_ENTRY LabPowerUp;
EVT_WDF_DEVICE_D0_EXIT LabPowerDown;
EVT_WDF_DEVICE_SURPRISE_REMOVAL LabRemoved;
EVT_WDF_DEVICE_FILE_CREATE LabCreate;
EVT_WDF_FILE_CLEANUP LabCleanup;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL LabControl;

static NTSTATUS LabStatus(WHBT_RESULT result)
{
    switch (result) {
    case WhbtOk: return STATUS_SUCCESS;
    case WhbtDenied: return STATUS_ACCESS_DENIED;
    case WhbtBusy: return STATUS_SHARING_VIOLATION;
    case WhbtUnknownCode: return STATUS_INVALID_DEVICE_REQUEST;
    case WhbtBadSize: return STATUS_INVALID_BUFFER_SIZE;
    case WhbtBadVersion: return STATUS_REVISION_MISMATCH;
    case WhbtWrongSession: return STATUS_INVALID_HANDLE;
    case WhbtNotReady: return STATUS_DEVICE_NOT_READY;
    case WhbtFailed: return STATUS_UNSUCCESSFUL;
    default: return STATUS_INVALID_PARAMETER;
    }
}

NTSTATUS DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING path)
{
    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config, LabAdd);
    return WdfDriverCreate(driver, path, WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
}

NTSTATUS LabAdd(WDFDRIVER driver, PWDFDEVICE_INIT init)
{
    WDF_PNPPOWER_EVENT_CALLBACKS power;
    WDF_FILEOBJECT_CONFIG files;
    WDF_OBJECT_ATTRIBUTES attributes;
    WDF_IO_QUEUE_CONFIG queue;
    WDFDEVICE device;
    NTSTATUS status;
    UNREFERENCED_PARAMETER(driver);

    WdfDeviceInitSetDeviceType(init, WHBT_DEVICE_TYPE);
    WdfDeviceInitSetCharacteristics(init, FILE_DEVICE_SECURE_OPEN, TRUE);
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&power);
    power.EvtDeviceD0Entry = LabPowerUp;
    power.EvtDeviceD0Exit = LabPowerDown;
    power.EvtDeviceSurpriseRemoval = LabRemoved;
    WdfDeviceInitSetPnpPowerEventCallbacks(init, &power);
    WDF_FILEOBJECT_CONFIG_INIT(&files, LabCreate, WDF_NO_EVENT_CALLBACK, LabCleanup);
    files.AutoForwardCleanupClose = WdfFalse;
    WdfDeviceInitSetFileObjectConfig(init, &files, WDF_NO_OBJECT_ATTRIBUTES);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, LAB_CONTEXT);
    status = WdfDeviceCreate(&init, &attributes, &device);
    if (!NT_SUCCESS(status)) return status;
    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
    attributes.ParentObject = device;
    status = WdfSpinLockCreate(&attributes, &LabContext(device)->lock);
    if (!NT_SUCCESS(status)) return status;

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queue, WdfIoQueueDispatchSequential);
    queue.PowerManaged = WdfTrue;
    queue.EvtIoDeviceControl = LabControl;
    status = WdfIoQueueCreate(device, &queue, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    if (!NT_SUCCESS(status)) return status;
    return WdfDeviceCreateDeviceInterface(device, &LabInterface, NULL);
}

NTSTATUS LabPowerUp(WDFDEVICE device, WDF_POWER_DEVICE_STATE previous)
{
    LAB_CONTEXT* ctx = LabContext(device);
    WHBT_RESULT result;
    UNREFERENCED_PARAMETER(previous);
    WdfSpinLockAcquire(ctx->lock);
    result = WhbtPowerUp(&ctx->state);
    WdfSpinLockRelease(ctx->lock);
    return LabStatus(result);
}

static void LabStop(WDFDEVICE device, BOOLEAN removed)
{
    LAB_CONTEXT* ctx = LabContext(device);
    WdfSpinLockAcquire(ctx->lock);
    WhbtPowerDown(&ctx->state, removed);
    WdfSpinLockRelease(ctx->lock);
}

NTSTATUS LabPowerDown(WDFDEVICE device, WDF_POWER_DEVICE_STATE target)
{
    UNREFERENCED_PARAMETER(target);
    LabStop(device, FALSE);
    return STATUS_SUCCESS;
}

void LabRemoved(WDFDEVICE device)
{
    LabStop(device, TRUE);
}

void LabCreate(WDFDEVICE device, WDFREQUEST request, WDFFILEOBJECT file)
{
    LAB_CONTEXT* ctx = LabContext(device);
    WHBT_RESULT result = WhbtDenied;
    PUNICODE_STRING name = file ? WdfFileObjectGetFileName(file) : NULL;
    WDF_REQUEST_PARAMETERS params;
    WDF_REQUEST_PARAMETERS_INIT(&params);
    WdfRequestGetParameters(request, &params);
    // The I/O manager checks the per-device service DACL from WhbtLab.inf.
    if (WdfRequestGetRequestorMode(request) == UserMode && name && !name->Length &&
        params.Parameters.Create.SecurityContext) {
        ACCESS_MASK desired = params.Parameters.Create.SecurityContext->DesiredAccess;
        WdfSpinLockAcquire(ctx->lock);
        result = WhbtOpen(&ctx->state, (UINT64)file, desired);
        WdfSpinLockRelease(ctx->lock);
    }
    WdfRequestComplete(request, LabStatus(result));
}

void LabCleanup(WDFFILEOBJECT file)
{
    LAB_CONTEXT* ctx = LabContext(WdfFileObjectGetDevice(file));
    WdfSpinLockAcquire(ctx->lock);
    WhbtCleanup(&ctx->state, (UINT64)file);
    WdfSpinLockRelease(ctx->lock);
}

void LabControl(WDFQUEUE queue, WDFREQUEST request, size_t output, size_t input, ULONG code)
{
    LAB_CONTEXT* ctx = LabContext(WdfIoQueueGetDevice(queue));
    WDFFILEOBJECT file = WdfRequestGetFileObject(request);
    PFILE_OBJECT object = file ? WdfFileObjectWdmGetFileObject(file) : NULL;
    size_t returned = 0;
    void* buffer;
    NTSTATUS status = STATUS_ACCESS_DENIED;
    if (object && WdfRequestGetRequestorMode(request) == UserMode) {
        UINT32 access = (object->ReadAccess ? FILE_READ_ACCESS : 0) |
                        (object->WriteAccess ? FILE_WRITE_ACCESS : 0);
        // Only METHOD_BUFFERED shares one system buffer for input and output.
        status = STATUS_INVALID_DEVICE_REQUEST;
        if (METHOD_FROM_CTL_CODE(code) == METHOD_BUFFERED) {
            status = WdfRequestRetrieveInputBuffer(request, sizeof(WHBT_REQUEST), &buffer, NULL);
            if (NT_SUCCESS(status)) {
                WdfSpinLockAcquire(ctx->lock);
                status = LabStatus(WhbtDispatch(&ctx->state, (UINT64)file, access,
                                               code, buffer, input, output, &returned));
                WdfSpinLockRelease(ctx->lock);
            }
        }
    }
    WdfRequestCompleteWithInformation(request, status, returned);
}

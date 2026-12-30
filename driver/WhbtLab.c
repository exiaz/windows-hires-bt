#include "driver_lifecycle.h"
#include <wdf.h>

typedef struct LAB_CONTEXT {
    WDFSPINLOCK lock;
    WHBT_DEVICE state;
    WDFQUEUE waits;
    WDFTIMER timer;
    UINT64 lastToken;
    ULONGLONG deadline;
    UINT16 pendingLength;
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
EVT_WDF_TIMER LabTimeout;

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
    WDF_TIMER_CONFIG timer;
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

    // A non-power-managed queue stays accessible during D0 exit for draining.
    WDF_IO_QUEUE_CONFIG_INIT(&queue, WdfIoQueueDispatchManual);
    queue.PowerManaged = WdfFalse;
    status = WdfIoQueueCreate(device, &queue, WDF_NO_OBJECT_ATTRIBUTES, &LabContext(device)->waits);
    if (!NT_SUCCESS(status)) return status;
    WDF_TIMER_CONFIG_INIT(&timer, LabTimeout);
    timer.AutomaticSerialization = FALSE;
    status = WdfTimerCreate(&timer, &attributes, &LabContext(device)->timer);
    if (!NT_SUCCESS(status)) return status;

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queue, WdfIoQueueDispatchSequential);
    queue.PowerManaged = WdfTrue;
    queue.EvtIoDeviceControl = LabControl;
    status = WdfIoQueueCreate(device, &queue, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    if (!NT_SUCCESS(status)) return status;
    return WdfDeviceCreateDeviceInterface(device, &WHBT_LAB_INTERFACE, NULL);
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

// Caller holds lock. KMDF owns queued requests, including CancelIoEx races.
// Only a successful dequeue transfers completion responsibility to this driver.
static WDFREQUEST LabTake(LAB_CONTEXT* ctx)
{
    WDFREQUEST pending;
    if (!NT_SUCCESS(WdfIoQueueRetrieveNextRequest(ctx->waits, &pending))) return NULL;
    return pending;
}

void LabTimeout(WDFTIMER timer)
{
    LAB_CONTEXT* ctx = LabContext((WDFDEVICE)WdfTimerGetParentObject(timer));
    WDFREQUEST pending = NULL;
    ULONGLONG now;
    WdfSpinLockAcquire(ctx->lock);
    now = KeQueryInterruptTime();
    // A callback from an earlier wait can run after the timer was restarted.
    if (ctx->state.powered) {
        if (now >= ctx->deadline) {
            pending = LabTake(ctx);
            if (pending) ctx->pendingLength = 0;
        } else {
            WdfTimerStart(timer, -(LONGLONG)(ctx->deadline - now));
        }
    }
    WdfSpinLockRelease(ctx->lock);
    if (pending) WdfRequestComplete(pending, STATUS_IO_TIMEOUT);
}

static void LabStop(WDFDEVICE device, BOOLEAN removed)
{
    LAB_CONTEXT* ctx = LabContext(device);
    WDFREQUEST pending;
    WdfSpinLockAcquire(ctx->lock);
    pending = LabTake(ctx);
    ctx->pendingLength = 0;
    WhbtPowerDown(&ctx->state, removed);
    WdfSpinLockRelease(ctx->lock);
    WdfTimerStop(ctx->timer, TRUE);
    if (pending) WdfRequestComplete(pending, removed ? STATUS_DEVICE_REMOVED : STATUS_CANCELLED);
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
        if (result == WhbtOk) {
            ctx->lastToken = 0;
            ctx->pendingLength = 0;
        }
        WdfSpinLockRelease(ctx->lock);
    }
    WdfRequestComplete(request, LabStatus(result));
}

void LabCleanup(WDFFILEOBJECT file)
{
    LAB_CONTEXT* ctx = LabContext(WdfFileObjectGetDevice(file));
    WDFREQUEST pending = NULL;
    WdfSpinLockAcquire(ctx->lock);
    if (ctx->state.binding.owner_file == (UINT64)file) {
        pending = LabTake(ctx);
        ctx->pendingLength = 0;
        WdfTimerStop(ctx->timer, FALSE);
    }
    WhbtCleanup(&ctx->state, (UINT64)file);
    WdfSpinLockRelease(ctx->lock);
    if (pending) WdfRequestComplete(pending, STATUS_CANCELLED);
}

static void LabAsync(LAB_CONTEXT* ctx, WDFFILEOBJECT file, WDFREQUEST request,
                     ULONG code, const void* buffer, size_t input, size_t output)
{
    WHBT_REQUEST header = {0};
    WDFREQUEST pending = NULL;
    NTSTATUS completion = code == WHBT_LAB_CANCEL ? STATUS_CANCELLED : STATUS_SUCCESS;
    NTSTATUS status;
    ULONG queued = 0;
    UINT16 pendingLength = 0;
    size_t returned = 0;
    WdfSpinLockAcquire(ctx->lock);
    if (!ctx->state.powered) {
        status = ctx->state.removed ? STATUS_DEVICE_REMOVED : STATUS_DEVICE_NOT_READY;
    } else {
        status = LabStatus(WhbtValidate(&ctx->state.binding, (UINT64)file, ctx->state.owner_access,
                                        code, buffer, input, output, &header));
    }
    if (NT_SUCCESS(status)) {
        if (code == WHBT_LAB_WAIT || code == WHBT_LAB_TRANSFER) {
            WdfIoQueueGetState(ctx->waits, &queued, NULL);
            if (queued) status = STATUS_DEVICE_BUSY;
            else if (header.token <= ctx->lastToken) status = STATUS_NOT_FOUND;
            else {
                status = WdfRequestForwardToIoQueue(request, ctx->waits);
                if (NT_SUCCESS(status)) {
                    ctx->lastToken = header.token;
                    ctx->pendingLength = header.length;
                    ctx->deadline = KeQueryInterruptTime() + WHBT_LAB_TIMEOUT_MS * 10000ull;
                    WdfTimerStart(ctx->timer, WDF_REL_TIMEOUT_IN_MS(WHBT_LAB_TIMEOUT_MS));
                    WdfSpinLockRelease(ctx->lock);
                    return;
                }
            }
        } else {
            WdfIoQueueGetState(ctx->waits, &queued, NULL);
            if (!queued || header.token != ctx->lastToken) {
                status = STATUS_NOT_FOUND;
            } else if (code == WHBT_LAB_COMPLETE &&
                       ((ctx->pendingLength == 0 && output != 0) ||
                        (ctx->pendingLength != 0 && output < ctx->pendingLength))) {
                status = STATUS_INVALID_BUFFER_SIZE;
            } else {
                pending = LabTake(ctx);
                if (!pending) {
                    status = STATUS_NOT_FOUND;
                } else {
                    pendingLength = ctx->pendingLength;
                    ctx->pendingLength = 0;
                    WdfTimerStop(ctx->timer, FALSE);
                    if (KeQueryInterruptTime() >= ctx->deadline) {
                        completion = STATUS_IO_TIMEOUT;
                        status = STATUS_NOT_FOUND;
                    }
                }
            }
        }
    }
    WdfSpinLockRelease(ctx->lock);
    if (pending) {
        if (code == WHBT_LAB_COMPLETE && NT_SUCCESS(status) && pendingLength > 0) {
            void* pendingInput = NULL;
            void* replyOutput = NULL;
            status = WdfRequestRetrieveInputBuffer(pending, sizeof(WHBT_REQUEST) + pendingLength,
                                                   &pendingInput, NULL);
            if (NT_SUCCESS(status)) {
                status = WdfRequestRetrieveOutputBuffer(request, pendingLength, &replyOutput, NULL);
            }
            if (NT_SUCCESS(status)) {
                RtlCopyMemory(replyOutput, (const UINT8*)pendingInput + sizeof(WHBT_REQUEST),
                              pendingLength);
                returned = pendingLength;
            } else {
                completion = STATUS_UNSUCCESSFUL;
            }
        }
        WdfRequestComplete(pending, completion);
    }
    WdfRequestCompleteWithInformation(request, status, returned);
}

void LabControl(WDFQUEUE queue, WDFREQUEST request, size_t output, size_t input, ULONG code)
{
    LAB_CONTEXT* ctx = LabContext(WdfIoQueueGetDevice(queue));
    WDFFILEOBJECT file = WdfRequestGetFileObject(request);
    size_t returned = 0;
    size_t retrieved = 0;
    void* buffer;
    NTSTATUS status = STATUS_ACCESS_DENIED;
    if (file && WdfRequestGetRequestorMode(request) == UserMode) {
        // Only METHOD_BUFFERED shares one system buffer for input and output.
        status = STATUS_INVALID_DEVICE_REQUEST;
        if (METHOD_FROM_CTL_CODE(code) == METHOD_BUFFERED) {
            status = WdfRequestRetrieveInputBuffer(request, sizeof(WHBT_REQUEST), &buffer, &retrieved);
            if (NT_SUCCESS(status) && retrieved < input) status = STATUS_INVALID_BUFFER_SIZE;
            if (NT_SUCCESS(status)) {
                if (code == WHBT_LAB_WAIT || code == WHBT_LAB_COMPLETE ||
                    code == WHBT_LAB_CANCEL || code == WHBT_LAB_TRANSFER) {
                    LabAsync(ctx, file, request, code, buffer, input, output);
                    return;
                }
                WdfSpinLockAcquire(ctx->lock);
                status = LabStatus(WhbtDispatch(&ctx->state, (UINT64)file, code,
                                               buffer, input, output, &returned));
                WdfSpinLockRelease(ctx->lock);
            }
        }
    }
    WdfRequestCompleteWithInformation(request, status, returned);
}

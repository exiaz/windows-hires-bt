#include "bth_channel_state.h"
#include <wdf.h>
#include <initguid.h>
#include <bthdef.h>
#include <bthddi.h>
#include <bthioctl.h>
#include <bthguid.h>

#define WHBT_AVDTP_PSM              0x0019u
#define WHBT_MEDIA_FLUSH_TIMEOUT_MS 96u
#define WHBT_MAX_SIG_WRITES         16
#define WHBT_BTH_POOL_TAG           'tbhW'

typedef struct BTH_SIG_WRITE_CTX {
    struct _BRB_L2CA_ACL_TRANSFER brb;
    UINT8 data[WHBT_MAX_SIGNAL];
} BTH_SIG_WRITE_CTX;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(BTH_SIG_WRITE_CTX, BthSigWriteCtx)

typedef struct BTH_REJECT_CTX {
    struct _BRB_L2CA_OPEN_CHANNEL brb;
} BTH_REJECT_CTX;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(BTH_REJECT_CTX, BthRejectCtx)

typedef struct BTH_CONTEXT {
    WDFDEVICE device;
    WDFIOTARGET target;
    WDFSPINLOCK lock;
    BTH_PROFILE_DRIVER_INTERFACE bthIf;
    BTH_ADDR remoteAddr;
    L2CAP_SERVER_HANDLE serverHandle;
    BOOLEAN psmRegistered;
    BOOLEAN bthIfReady;

    WHBT_BTH_STATE state;

    // Non-power-managed manual queues for cancellable async service requests.
    WDFQUEUE eventQueue;
    WDFQUEUE sigReadQueue;
    WDFQUEUE openQueue;
    WDFQUEUE mediaQueue;
    WDFTIMER mediaTimer;

    // Reusable driver-owned BRB requests and non-paged buffers.
    WDFREQUEST sigOpenReq;
    WDFREQUEST mediaOpenReq;
    WDFREQUEST sigCloseReq;
    WDFREQUEST mediaCloseReq;
    WDFREQUEST sigReadReq;
    WDFREQUEST mediaWriteReq;

    struct _BRB_L2CA_OPEN_CHANNEL sigOpenBrb;
    struct _BRB_L2CA_OPEN_CHANNEL mediaOpenBrb;
    struct _BRB_L2CA_CLOSE_CHANNEL sigCloseBrb;
    struct _BRB_L2CA_CLOSE_CHANNEL mediaCloseBrb;
    struct _BRB_L2CA_ACL_TRANSFER sigReadBrb;
    struct _BRB_L2CA_ACL_TRANSFER mediaWriteBrb;

    UINT8 sigReadBuf[WHBT_MAX_SIGNAL];
    UINT8 mediaTxBuf[WHBT_MAX_MEDIA];

    ULONGLONG mediaDeadline;
    BOOLEAN sigReadBusy;
    BOOLEAN mediaBrbBusy;
    BOOLEAN openWaitIsMedia;
    LONG sigWritesInFlight;
} BTH_CONTEXT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(BTH_CONTEXT, BthContext)

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD BthDeviceAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE BthPrepareHardware;
EVT_WDF_DEVICE_D0_ENTRY BthPowerUp;
EVT_WDF_DEVICE_D0_EXIT BthPowerDown;
EVT_WDF_DEVICE_SURPRISE_REMOVAL BthRemoved;
EVT_WDF_DEVICE_FILE_CREATE BthFileCreate;
EVT_WDF_FILE_CLEANUP BthFileCleanup;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL BthControl;
EVT_WDF_IO_QUEUE_IO_CANCELED_ON_QUEUE BthMediaCanceled;
EVT_WDF_TIMER BthMediaTimeout;
EVT_WDF_REQUEST_COMPLETION_ROUTINE BthOpenComplete;
EVT_WDF_REQUEST_COMPLETION_ROUTINE BthCloseComplete;
EVT_WDF_REQUEST_COMPLETION_ROUTINE BthSigReadComplete;
EVT_WDF_REQUEST_COMPLETION_ROUTINE BthSigWriteComplete;
EVT_WDF_REQUEST_COMPLETION_ROUTINE BthMediaWriteComplete;
EVT_WDF_REQUEST_COMPLETION_ROUTINE BthRejectComplete;

static NTSTATUS BthMapResult(WHBT_RESULT result)
{
    switch (result) {
    case WhbtOk: return STATUS_SUCCESS;
    case WhbtDenied: return STATUS_ACCESS_DENIED;
    case WhbtBusy: return STATUS_DEVICE_BUSY;
    case WhbtUnknownCode: return STATUS_INVALID_DEVICE_REQUEST;
    case WhbtBadSize: return STATUS_INVALID_BUFFER_SIZE;
    case WhbtBadVersion: return STATUS_REVISION_MISMATCH;
    case WhbtWrongSession: return STATUS_INVALID_HANDLE;
    case WhbtNotReady: return STATUS_DEVICE_NOT_READY;
    case WhbtStale: return STATUS_NOT_FOUND;
    case WhbtCancelled: return STATUS_CANCELLED;
    case WhbtFailed: return STATUS_UNSUCCESSFUL;
    default: return STATUS_INVALID_PARAMETER;
    }
}

static WDFREQUEST BthTakeQueue(WDFQUEUE queue)
{
    WDFREQUEST req = NULL;
    if (!NT_SUCCESS(WdfIoQueueRetrieveNextRequest(queue, &req))) return NULL;
    return req;
}

static VOID BthFormatBrb(_In_ WDFREQUEST request, _In_ PVOID brb)
{
    IO_STACK_LOCATION stack;
    RtlZeroMemory(&stack, sizeof(stack));
    stack.MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
    stack.Parameters.DeviceIoControl.IoControlCode = IOCTL_INTERNAL_BTH_SUBMIT_BRB;
    stack.Parameters.Others.Argument1 = brb;
    WdfRequestWdmFormatUsingStackLocation(request, &stack);
}

static NTSTATUS BthSendBrbAsync(_In_ BTH_CONTEXT* ctx, _In_ WDFREQUEST request, _In_ PVOID brb,
                                _In_ PFN_WDF_REQUEST_COMPLETION_ROUTINE completion,
                                _In_opt_ WDFCONTEXT context)
{
    WDF_REQUEST_REUSE_PARAMS reuse;
    WDF_REQUEST_REUSE_PARAMS_INIT(&reuse, WDF_REQUEST_REUSE_NO_FLAGS, STATUS_SUCCESS);
    WdfRequestReuse(request, &reuse);
    BthFormatBrb(request, brb);
    WdfRequestSetCompletionRoutine(request, completion, context);
    if (!WdfRequestSend(request, ctx->target, WDF_NO_SEND_OPTIONS)) {
        return WdfRequestGetStatus(request);
    }
    return STATUS_PENDING;
}

_IRQL_requires_(PASSIVE_LEVEL)
static NTSTATUS BthSendBrbSync(_In_ BTH_CONTEXT* ctx, _In_ PVOID brb)
{
    WDF_OBJECT_ATTRIBUTES attrs;
    WDF_REQUEST_SEND_OPTIONS opts;
    WDFREQUEST req = NULL;
    NTSTATUS status;

    WDF_OBJECT_ATTRIBUTES_INIT(&attrs);
    attrs.ParentObject = ctx->device;
    status = WdfRequestCreate(&attrs, ctx->target, &req);
    if (!NT_SUCCESS(status)) return status;

    BthFormatBrb(req, brb);
    WDF_REQUEST_SEND_OPTIONS_INIT(&opts, WDF_REQUEST_SEND_OPTION_SYNCHRONOUS);
    (VOID)WdfRequestSend(req, ctx->target, &opts);
    status = WdfRequestGetStatus(req);
    WdfObjectDelete(req);
    return status;
}

// Complete a queued WHBT_WAIT_EVENT if one is waiting and status changed.
static VOID BthCompleteEventRequest(_In_ WDFREQUEST eventReq, _In_ const WHBT_STATUS* snapshot)
{
    void* outBuf = NULL;
    NTSTATUS status = WdfRequestRetrieveOutputBuffer(eventReq, sizeof(*snapshot), &outBuf, NULL);
    if (NT_SUCCESS(status)) {
        RtlCopyMemory(outBuf, snapshot, sizeof(*snapshot));
        WdfRequestCompleteWithInformation(eventReq, STATUS_SUCCESS, sizeof(*snapshot));
    } else {
        WdfRequestCompleteWithInformation(eventReq, status, 0);
    }
}

static VOID BthNotifyEventLocked(_In_ BTH_CONTEXT* ctx, _Out_ WDFREQUEST* outEventReq,
                                 _Out_ WHBT_STATUS* outSnapshot)
{
    *outEventReq = NULL;
    RtlZeroMemory(outSnapshot, sizeof(*outSnapshot));
    if (!ctx->state.status_dirty || !ctx->state.device.binding.owner_file) return;
    *outEventReq = BthTakeQueue(ctx->eventQueue);
    if (*outEventReq) {
        WhbtBthFillStatus(&ctx->state, outSnapshot, TRUE);
    }
}

static VOID BthCloseHandleAsync(_In_ BTH_CONTEXT* ctx, _In_ BOOLEAN isMedia, _In_ UINT64 handle)
{
    struct _BRB_L2CA_CLOSE_CHANNEL* brb;
    WDFREQUEST req;
    if (!handle || !ctx->bthIfReady) return;
    brb = isMedia ? &ctx->mediaCloseBrb : &ctx->sigCloseBrb;
    req = isMedia ? ctx->mediaCloseReq : ctx->sigCloseReq;
    RtlZeroMemory(brb, sizeof(*brb));
    ctx->bthIf.BthInitializeBrb((PBRB)brb, BRB_L2CA_CLOSE_CHANNEL);
    brb->BtAddress = ctx->remoteAddr;
    brb->ChannelHandle = (L2CAP_CHANNEL_HANDLE)(ULONG_PTR)handle;
    (VOID)BthSendBrbAsync(ctx, req, brb, BthCloseComplete, ctx);
}

_IRQL_requires_(PASSIVE_LEVEL)
static VOID BthCloseHandleSync(_In_ BTH_CONTEXT* ctx, _In_ UINT64 handle)
{
    struct _BRB_L2CA_CLOSE_CHANNEL brb;
    if (!handle || !ctx->bthIfReady) return;
    RtlZeroMemory(&brb, sizeof(brb));
    ctx->bthIf.BthInitializeBrb((PBRB)&brb, BRB_L2CA_CLOSE_CHANNEL);
    brb.BtAddress = ctx->remoteAddr;
    brb.ChannelHandle = (L2CAP_CHANNEL_HANDLE)(ULONG_PTR)handle;
    (VOID)BthSendBrbSync(ctx, &brb);
}

static VOID BthStartSignalReader(_In_ BTH_CONTEXT* ctx)
{
    UINT64 handle = 0;
    NTSTATUS status;

    WdfSpinLockAcquire(ctx->lock);
    if (ctx->state.device.powered && ctx->state.signal.phase == WhbtChanOpen &&
        ctx->state.signal.handle && !ctx->sigReadBusy) {
        handle = ctx->state.signal.handle;
        ctx->sigReadBusy = TRUE;
    }
    WdfSpinLockRelease(ctx->lock);
    if (!handle) return;

    RtlZeroMemory(&ctx->sigReadBrb, sizeof(ctx->sigReadBrb));
    ctx->bthIf.BthInitializeBrb((PBRB)&ctx->sigReadBrb, BRB_L2CA_ACL_TRANSFER);
    ctx->sigReadBrb.BtAddress = ctx->remoteAddr;
    ctx->sigReadBrb.ChannelHandle = (L2CAP_CHANNEL_HANDLE)(ULONG_PTR)handle;
    ctx->sigReadBrb.TransferFlags = ACL_TRANSFER_DIRECTION_IN | ACL_SHORT_TRANSFER_OK;
    ctx->sigReadBrb.Buffer = ctx->sigReadBuf;
    ctx->sigReadBrb.BufferSize = sizeof(ctx->sigReadBuf);
    ctx->sigReadBrb.BufferMDL = NULL;

    status = BthSendBrbAsync(ctx, ctx->sigReadReq, &ctx->sigReadBrb, BthSigReadComplete, ctx);
    if (status != STATUS_PENDING) {
        WdfSpinLockAcquire(ctx->lock);
        ctx->sigReadBusy = FALSE;
        WdfSpinLockRelease(ctx->lock);
    }
}

static VOID BthChannelIndication(_In_ PVOID context, _In_ INDICATION_CODE indication,
                                 _In_ PINDICATION_PARAMETERS params)
{
    BTH_CONTEXT* ctx = (BTH_CONTEXT*)context;
    BOOLEAN isMedia;
    BOOLEAN closed;
    UINT64 handle;
    UINT64 cascadeMedia = 0;
    WDFREQUEST eventReq = NULL;
    WDFREQUEST readReq = NULL;
    WDFREQUEST mediaReq = NULL;
    WHBT_STATUS snapshot;

    if (indication != IndicationRemoteDisconnect || !ctx || !params) return;
    handle = (UINT64)(ULONG_PTR)params->ConnectionHandle;

    WdfSpinLockAcquire(ctx->lock);
    isMedia = (ctx->state.media.handle == handle) ? TRUE : FALSE;
    closed = WhbtBthChannelClosed(&ctx->state, isMedia, handle, &cascadeMedia);
    if (closed) {
        if (isMedia || cascadeMedia) {
            mediaReq = BthTakeQueue(ctx->mediaQueue);
            WdfTimerStop(ctx->mediaTimer, FALSE);
        }
        if (!isMedia) {
            readReq = BthTakeQueue(ctx->sigReadQueue);
        }
        BthNotifyEventLocked(ctx, &eventReq, &snapshot);
    }
    WdfSpinLockRelease(ctx->lock);

    if (mediaReq) WdfRequestComplete(mediaReq, STATUS_CANCELLED);
    if (readReq) WdfRequestComplete(readReq, STATUS_CANCELLED);
    if (eventReq) BthCompleteEventRequest(eventReq, &snapshot);
    if (cascadeMedia) BthCloseHandleAsync(ctx, TRUE, cascadeMedia);
    // The stack keeps a remotely closed channel, and its pending read, until the driver closes it too.
    if (closed) BthCloseHandleAsync(ctx, isMedia, handle);
}

static VOID BthFillChannelConfig(_In_ BTH_CONTEXT* ctx, _In_ BOOLEAN isMedia,
                                 _Inout_ struct _BRB_L2CA_OPEN_CHANNEL* brb)
{
    brb->BtAddress = ctx->remoteAddr;
    brb->ChannelFlags = CF_ROLE_EITHER;

    brb->ConfigOut.Flags = CFG_MTU;
    brb->ConfigOut.Mtu.Max = L2CAP_MAX_MTU;
    brb->ConfigOut.Mtu.Min = L2CAP_MIN_MTU;
    brb->ConfigOut.Mtu.Preferred = L2CAP_MAX_MTU;

    brb->ConfigIn.Flags = CFG_MTU;
    brb->ConfigIn.Mtu.Max = isMedia ? (USHORT)WHBT_MAX_MEDIA : (USHORT)WHBT_MAX_SIGNAL;
    brb->ConfigIn.Mtu.Min = L2CAP_MIN_MTU;
    brb->ConfigIn.Mtu.Preferred = brb->ConfigIn.Mtu.Max;

    if (isMedia) {
        brb->ConfigOut.Flags |= CFG_FLUSHTO;
        brb->ConfigOut.FlushTO.Max = WHBT_MEDIA_FLUSH_TIMEOUT_MS;
        brb->ConfigOut.FlushTO.Min = WHBT_MEDIA_FLUSH_TIMEOUT_MS;
        brb->ConfigOut.FlushTO.Preferred = WHBT_MEDIA_FLUSH_TIMEOUT_MS;
    }

    brb->IncomingQueueDepth = WHBT_SIGNAL_RING_CAP;
    brb->CallbackFlags = CALLBACK_DISCONNECT;
    brb->Callback = BthChannelIndication;
    brb->CallbackContext = ctx;
    brb->ReferenceObject = (PVOID)WdfDeviceWdmGetDeviceObject(ctx->device);
}

static VOID BthRejectIncoming(_In_ BTH_CONTEXT* ctx, _In_ PINDICATION_PARAMETERS params)
{
    WDF_OBJECT_ATTRIBUTES attrs;
    WDFREQUEST req = NULL;
    BTH_REJECT_CTX* reject;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attrs, BTH_REJECT_CTX);
    attrs.ParentObject = ctx->device;
    if (!NT_SUCCESS(WdfRequestCreate(&attrs, ctx->target, &req))) return;

    reject = BthRejectCtx(req);
    RtlZeroMemory(&reject->brb, sizeof(reject->brb));
    ctx->bthIf.BthInitializeBrb((PBRB)&reject->brb, BRB_L2CA_OPEN_CHANNEL_RESPONSE);
    reject->brb.BtAddress = params->BtAddress;
    reject->brb.ChannelHandle = params->ConnectionHandle;
    reject->brb.Response = CONNECT_RSP_RESULT_NO_RESOURCES;

    BthFormatBrb(req, &reject->brb);
    WdfRequestSetCompletionRoutine(req, BthRejectComplete, NULL);
    if (!WdfRequestSend(req, ctx->target, WDF_NO_SEND_OPTIONS)) {
        WdfObjectDelete(req);
    }
}

static VOID BthServerIndication(_In_ PVOID context, _In_ INDICATION_CODE indication,
                                _In_ PINDICATION_PARAMETERS params)
{
    BTH_CONTEXT* ctx = (BTH_CONTEXT*)context;
    BOOLEAN isMedia = FALSE;
    WHBT_RESULT claim;
    struct _BRB_L2CA_OPEN_CHANNEL* brb;
    WDFREQUEST req;
    NTSTATUS status;

    if (indication != IndicationRemoteConnect || !ctx || !params) return;
    // Address filter guard: never accept connections intended for another sink.
    if (params->BtAddress != ctx->remoteAddr) {
        BthRejectIncoming(ctx, params);
        return;
    }

    WdfSpinLockAcquire(ctx->lock);
    claim = WhbtBthBeginOpenIn(&ctx->state, &isMedia);
    WdfSpinLockRelease(ctx->lock);
    if (claim != WhbtOk) {
        BthRejectIncoming(ctx, params);
        return;
    }

    brb = isMedia ? &ctx->mediaOpenBrb : &ctx->sigOpenBrb;
    req = isMedia ? ctx->mediaOpenReq : ctx->sigOpenReq;
    RtlZeroMemory(brb, sizeof(*brb));
    ctx->bthIf.BthInitializeBrb((PBRB)brb, BRB_L2CA_OPEN_CHANNEL_RESPONSE);
    BthFillChannelConfig(ctx, isMedia, brb);
    brb->ChannelHandle = params->ConnectionHandle;
    brb->Response = CONNECT_RSP_RESULT_SUCCESS;

    status = BthSendBrbAsync(ctx, req, brb, BthOpenComplete, (WDFCONTEXT)(ULONG_PTR)isMedia);
    if (status != STATUS_PENDING) {
        WDFREQUEST eventReq = NULL;
        WHBT_STATUS snapshot;
        WdfSpinLockAcquire(ctx->lock);
        (VOID)WhbtBthCompleteOpen(&ctx->state, isMedia, FALSE, 0, 0);
        BthNotifyEventLocked(ctx, &eventReq, &snapshot);
        WdfSpinLockRelease(ctx->lock);
        if (eventReq) BthCompleteEventRequest(eventReq, &snapshot);
    }
}

void BthRejectComplete(WDFREQUEST request, WDFIOTARGET target,
                       PWDF_REQUEST_COMPLETION_PARAMS params, WDFCONTEXT context)
{
    UNREFERENCED_PARAMETER(target);
    UNREFERENCED_PARAMETER(params);
    UNREFERENCED_PARAMETER(context);
    WdfObjectDelete(request);
}

void BthCloseComplete(WDFREQUEST request, WDFIOTARGET target,
                      PWDF_REQUEST_COMPLETION_PARAMS params, WDFCONTEXT context)
{
    UNREFERENCED_PARAMETER(request);
    UNREFERENCED_PARAMETER(target);
    UNREFERENCED_PARAMETER(params);
    UNREFERENCED_PARAMETER(context);
}

void BthOpenComplete(WDFREQUEST request, WDFIOTARGET target,
                     PWDF_REQUEST_COMPLETION_PARAMS params, WDFCONTEXT context)
{
    BTH_CONTEXT* ctx = BthContext(WdfIoTargetGetDevice(target));
    BOOLEAN isMedia = (BOOLEAN)((ULONG_PTR)context != 0);
    struct _BRB_L2CA_OPEN_CHANNEL* brb = isMedia ? &ctx->mediaOpenBrb : &ctx->sigOpenBrb;
    NTSTATUS brbStatus = params->IoStatus.Status;
    UINT64 handle = NT_SUCCESS(brbStatus) ? (UINT64)(ULONG_PTR)brb->ChannelHandle : 0;
    UINT16 outMtu = NT_SUCCESS(brbStatus) ? brb->OutResults.Params.Mtu : 0;
    WHBT_RESULT stateResult;
    WDFREQUEST openReq = NULL;
    WDFREQUEST eventReq = NULL;
    WHBT_STATUS snapshot;
    BOOLEAN closeOrphan = FALSE;

    UNREFERENCED_PARAMETER(request);

    WdfSpinLockAcquire(ctx->lock);
    stateResult = WhbtBthCompleteOpen(&ctx->state, isMedia,
                                      NT_SUCCESS(brbStatus) ? TRUE : FALSE, handle, outMtu);
    if (stateResult != WhbtOk && handle) {
        closeOrphan = TRUE;
    }
    if (ctx->openWaitIsMedia == isMedia) {
        openReq = BthTakeQueue(ctx->openQueue);
    }
    BthNotifyEventLocked(ctx, &eventReq, &snapshot);
    WdfSpinLockRelease(ctx->lock);

    if (closeOrphan) {
        BthCloseHandleAsync(ctx, isMedia, handle);
    } else if (stateResult == WhbtOk && !isMedia) {
        BthStartSignalReader(ctx);
    }

    if (openReq) {
        NTSTATUS reply = NT_SUCCESS(brbStatus) ? BthMapResult(stateResult) : brbStatus;
        WdfRequestComplete(openReq, reply);
    }
    if (eventReq) {
        BthCompleteEventRequest(eventReq, &snapshot);
    }
}

void BthSigReadComplete(WDFREQUEST request, WDFIOTARGET target,
                        PWDF_REQUEST_COMPLETION_PARAMS params, WDFCONTEXT context)
{
    BTH_CONTEXT* ctx = (BTH_CONTEXT*)context;
    NTSTATUS status = params->IoStatus.Status;
    WDFREQUEST readReq = NULL;
    size_t copyLen = 0;
    UINT8 sdu[WHBT_MAX_SIGNAL];
    BOOLEAN rearm = FALSE;

    UNREFERENCED_PARAMETER(request);
    UNREFERENCED_PARAMETER(target);

    WdfSpinLockAcquire(ctx->lock);
    ctx->sigReadBusy = FALSE;
    if (!NT_SUCCESS(status) && ctx->state.signal.phase == WhbtChanOpen &&
        ctx->state.signal.handle != (UINT64)(ULONG_PTR)ctx->sigReadBrb.ChannelHandle) {
        rearm = TRUE; // The read of an old channel ended after the new channel opened.
    }
    if (NT_SUCCESS(status) && ctx->state.device.powered &&
        ctx->state.signal.phase == WhbtChanOpen) {
        ULONG bytes = ctx->sigReadBrb.BufferSize;
        if (bytes >= 2 && bytes <= WHBT_MAX_SIGNAL) {
            (VOID)WhbtBthPushSignal(&ctx->state, ctx->sigReadBuf, bytes);
            readReq = BthTakeQueue(ctx->sigReadQueue);
            if (readReq) {
                WHBT_RESULT pop = WhbtBthPopSignal(&ctx->state, sdu, sizeof(sdu), &copyLen);
                if (pop != WhbtOk) {
                    copyLen = 0;
                }
            }
        }
        rearm = TRUE;
    }
    WdfSpinLockRelease(ctx->lock);

    if (readReq) {
        if (copyLen > 0) {
            void* outBuf = NULL;
            NTSTATUS outStatus = WdfRequestRetrieveOutputBuffer(readReq, copyLen, &outBuf, NULL);
            if (NT_SUCCESS(outStatus)) {
                RtlCopyMemory(outBuf, sdu, copyLen);
                WdfRequestCompleteWithInformation(readReq, STATUS_SUCCESS, copyLen);
            } else {
                WdfRequestCompleteWithInformation(readReq, STATUS_INVALID_BUFFER_SIZE, 0);
            }
        } else {
            WdfRequestComplete(readReq, STATUS_UNSUCCESSFUL);
        }
    }
    if (rearm) BthStartSignalReader(ctx);
}

void BthSigWriteComplete(WDFREQUEST request, WDFIOTARGET target,
                         PWDF_REQUEST_COMPLETION_PARAMS params, WDFCONTEXT context)
{
    BTH_CONTEXT* ctx = (BTH_CONTEXT*)context;
    UNREFERENCED_PARAMETER(target);
    UNREFERENCED_PARAMETER(params);
    if (ctx) InterlockedDecrement(&ctx->sigWritesInFlight);
    WdfObjectDelete(request);
}

void BthMediaWriteComplete(WDFREQUEST request, WDFIOTARGET target,
                           PWDF_REQUEST_COMPLETION_PARAMS params, WDFCONTEXT context)
{
    BTH_CONTEXT* ctx = (BTH_CONTEXT*)context;
    WDFREQUEST userReq = NULL;
    NTSTATUS status = params->IoStatus.Status;

    UNREFERENCED_PARAMETER(request);
    UNREFERENCED_PARAMETER(target);

    WdfSpinLockAcquire(ctx->lock);
    ctx->mediaBrbBusy = FALSE;
    (VOID)WhbtBthFinishMedia(&ctx->state, 0);
    WdfTimerStop(ctx->mediaTimer, FALSE);
    userReq = BthTakeQueue(ctx->mediaQueue);
    WdfSpinLockRelease(ctx->lock);

    if (userReq) {
        WdfRequestComplete(userReq, status);
    }
}

void BthMediaCanceled(WDFQUEUE queue, WDFREQUEST request)
{
    BTH_CONTEXT* ctx = BthContext(WdfIoQueueGetDevice(queue));
    BOOLEAN cancelBrb = FALSE;

    WdfSpinLockAcquire(ctx->lock);
    cancelBrb = ctx->mediaBrbBusy;
    WdfTimerStop(ctx->mediaTimer, FALSE);
    WdfSpinLockRelease(ctx->lock);

    if (cancelBrb) {
        (VOID)WdfRequestCancelSentRequest(ctx->mediaWriteReq);
    }
    WdfRequestComplete(request, STATUS_CANCELLED);
}

void BthMediaTimeout(WDFTIMER timer)
{
    BTH_CONTEXT* ctx = BthContext((WDFDEVICE)WdfTimerGetParentObject(timer));
    WDFREQUEST userReq = NULL;
    BOOLEAN cancelBrb = FALSE;
    ULONGLONG now;

    WdfSpinLockAcquire(ctx->lock);
    now = KeQueryInterruptTime();
    if (ctx->state.device.powered && ctx->state.media_in_flight) {
        if (now >= ctx->mediaDeadline) {
            userReq = BthTakeQueue(ctx->mediaQueue);
            cancelBrb = ctx->mediaBrbBusy;
        } else {
            WdfTimerStart(timer, -(LONGLONG)(ctx->mediaDeadline - now));
        }
    }
    WdfSpinLockRelease(ctx->lock);

    if (cancelBrb) (VOID)WdfRequestCancelSentRequest(ctx->mediaWriteReq);
    if (userReq) WdfRequestComplete(userReq, STATUS_IO_TIMEOUT);
}

_IRQL_requires_(PASSIVE_LEVEL)
static NTSTATUS BthQueryRemoteAddress(_In_ BTH_CONTEXT* ctx)
{
    BTH_DEVICE_INFO info;
    WDF_MEMORY_DESCRIPTOR outDesc;
    NTSTATUS status;

    RtlZeroMemory(&info, sizeof(info));
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&outDesc, &info, sizeof(info));
    status = WdfIoTargetSendInternalIoctlSynchronously(
        ctx->target, NULL, IOCTL_INTERNAL_BTHENUM_GET_DEVINFO, NULL, &outDesc, NULL, NULL);
    if (NT_SUCCESS(status)) {
        ctx->remoteAddr = info.address;
    }
    return status;
}

_IRQL_requires_(PASSIVE_LEVEL)
static NTSTATUS BthRegisterServer(_In_ BTH_CONTEXT* ctx)
{
    struct _BRB_PSM psm;
    struct _BRB_L2CA_REGISTER_SERVER reg;
    NTSTATUS status;

    RtlZeroMemory(&psm, sizeof(psm));
    ctx->bthIf.BthInitializeBrb((PBRB)&psm, BRB_REGISTER_PSM);
    psm.Psm = WHBT_AVDTP_PSM;
    ctx->psmRegistered = NT_SUCCESS(BthSendBrbSync(ctx, &psm)) ? TRUE : FALSE;

    RtlZeroMemory(&reg, sizeof(reg));
    ctx->bthIf.BthInitializeBrb((PBRB)&reg, BRB_L2CA_REGISTER_SERVER);
    reg.BtAddress = ctx->remoteAddr;
    reg.PSM = WHBT_AVDTP_PSM;
    reg.IndicationFlags = 0;
    reg.IndicationCallback = BthServerIndication;
    reg.IndicationCallbackContext = ctx;
    reg.ReferenceObject = (PVOID)WdfDeviceWdmGetDeviceObject(ctx->device);
    status = BthSendBrbSync(ctx, &reg);
    if (NT_SUCCESS(status)) {
        ctx->serverHandle = reg.ServerHandle;
    }
    return status;
}

_IRQL_requires_(PASSIVE_LEVEL)
static VOID BthUnregisterServer(_In_ BTH_CONTEXT* ctx)
{
    if (ctx->serverHandle) {
        struct _BRB_L2CA_UNREGISTER_SERVER unreg;
        RtlZeroMemory(&unreg, sizeof(unreg));
        ctx->bthIf.BthInitializeBrb((PBRB)&unreg, BRB_L2CA_UNREGISTER_SERVER);
        unreg.BtAddress = ctx->remoteAddr;
        unreg.Psm = WHBT_AVDTP_PSM;
        unreg.ServerHandle = ctx->serverHandle;
        (VOID)BthSendBrbSync(ctx, &unreg);
        ctx->serverHandle = NULL;
    }
    if (ctx->psmRegistered) {
        struct _BRB_PSM psm;
        RtlZeroMemory(&psm, sizeof(psm));
        ctx->bthIf.BthInitializeBrb((PBRB)&psm, BRB_UNREGISTER_PSM);
        psm.Psm = WHBT_AVDTP_PSM;
        (VOID)BthSendBrbSync(ctx, &psm);
        ctx->psmRegistered = FALSE;
    }
}

_IRQL_requires_(PASSIVE_LEVEL)
static VOID BthDrainAndStop(_In_ BTH_CONTEXT* ctx, _In_ BOOLEAN removed)
{
    WDFREQUEST eventReq, readReq, openReq, mediaReq;
    UINT64 mediaHandle, sigHandle;
    NTSTATUS completeStatus = removed ? STATUS_DEVICE_REMOVED : STATUS_CANCELLED;

    WdfSpinLockAcquire(ctx->lock);
    eventReq = BthTakeQueue(ctx->eventQueue);
    readReq = BthTakeQueue(ctx->sigReadQueue);
    openReq = BthTakeQueue(ctx->openQueue);
    mediaReq = BthTakeQueue(ctx->mediaQueue);
    mediaHandle = ctx->state.media.handle;
    sigHandle = ctx->state.signal.handle;
    WhbtBthPowerDown(&ctx->state, removed);
    WdfSpinLockRelease(ctx->lock);

    WdfTimerStop(ctx->mediaTimer, TRUE);
    (VOID)WdfRequestCancelSentRequest(ctx->sigOpenReq);
    (VOID)WdfRequestCancelSentRequest(ctx->mediaOpenReq);
    (VOID)WdfRequestCancelSentRequest(ctx->sigReadReq);
    (VOID)WdfRequestCancelSentRequest(ctx->mediaWriteReq);

    if (eventReq) WdfRequestComplete(eventReq, completeStatus);
    if (readReq) WdfRequestComplete(readReq, completeStatus);
    if (openReq) WdfRequestComplete(openReq, completeStatus);
    if (mediaReq) WdfRequestComplete(mediaReq, completeStatus);

    BthUnregisterServer(ctx);
    BthCloseHandleSync(ctx, mediaHandle);
    BthCloseHandleSync(ctx, sigHandle);
}

NTSTATUS BthPrepareHardware(WDFDEVICE device, WDFCMRESLIST raw, WDFCMRESLIST translated)
{
    BTH_CONTEXT* ctx = BthContext(device);
    NTSTATUS status;
    UNREFERENCED_PARAMETER(raw);
    UNREFERENCED_PARAMETER(translated);

    status = WdfFdoQueryForInterface(device, &GUID_BTHDDI_PROFILE_DRIVER_INTERFACE,
                                     (PINTERFACE)&ctx->bthIf, sizeof(ctx->bthIf),
                                     BTHDDI_PROFILE_DRIVER_INTERFACE_VERSION_FOR_QI, NULL);
    if (!NT_SUCCESS(status)) return status;
    ctx->bthIfReady = TRUE;
    return BthQueryRemoteAddress(ctx);
}

NTSTATUS BthPowerUp(WDFDEVICE device, WDF_POWER_DEVICE_STATE previous)
{
    BTH_CONTEXT* ctx = BthContext(device);
    WHBT_RESULT result;
    NTSTATUS status;
    UNREFERENCED_PARAMETER(previous);

    WdfSpinLockAcquire(ctx->lock);
    result = WhbtBthPowerUp(&ctx->state);
    WdfSpinLockRelease(ctx->lock);
    if (result != WhbtOk) return BthMapResult(result);

    status = BthRegisterServer(ctx);
    if (!NT_SUCCESS(status)) {
        WdfSpinLockAcquire(ctx->lock);
        WhbtBthPowerDown(&ctx->state, FALSE);
        WdfSpinLockRelease(ctx->lock);
        return status;
    }
    return STATUS_SUCCESS;
}

NTSTATUS BthPowerDown(WDFDEVICE device, WDF_POWER_DEVICE_STATE target)
{
    UNREFERENCED_PARAMETER(target);
    BthDrainAndStop(BthContext(device), FALSE);
    return STATUS_SUCCESS;
}

void BthRemoved(WDFDEVICE device)
{
    BthDrainAndStop(BthContext(device), TRUE);
}

void BthFileCreate(WDFDEVICE device, WDFREQUEST request, WDFFILEOBJECT file)
{
    BTH_CONTEXT* ctx = BthContext(device);
    WHBT_RESULT result = WhbtDenied;
    PUNICODE_STRING name = file ? WdfFileObjectGetFileName(file) : NULL;
    WDF_REQUEST_PARAMETERS params;
    WDF_REQUEST_PARAMETERS_INIT(&params);
    WdfRequestGetParameters(request, &params);

    if (WdfRequestGetRequestorMode(request) == UserMode && name && !name->Length &&
        params.Parameters.Create.SecurityContext) {
        ACCESS_MASK desired = params.Parameters.Create.SecurityContext->DesiredAccess;
        WdfSpinLockAcquire(ctx->lock);
        result = WhbtBthOpen(&ctx->state, (UINT64)file, desired);
        WdfSpinLockRelease(ctx->lock);
    }
    WdfRequestComplete(request, result == WhbtBusy ? STATUS_SHARING_VIOLATION : BthMapResult(result));
}

void BthFileCleanup(WDFFILEOBJECT file)
{
    BTH_CONTEXT* ctx = BthContext(WdfFileObjectGetDevice(file));
    WDFREQUEST eventReq = NULL;
    WDFREQUEST readReq = NULL;
    WDFREQUEST openReq = NULL;
    WDFREQUEST mediaReq = NULL;
    UINT64 mediaHandle = 0;
    BOOLEAN cancelMediaBrb = FALSE;

    WdfSpinLockAcquire(ctx->lock);
    if (ctx->state.device.binding.owner_file == (UINT64)file) {
        eventReq = BthTakeQueue(ctx->eventQueue);
        readReq = BthTakeQueue(ctx->sigReadQueue);
        openReq = BthTakeQueue(ctx->openQueue);
        mediaReq = BthTakeQueue(ctx->mediaQueue);
        cancelMediaBrb = ctx->mediaBrbBusy;
        WdfTimerStop(ctx->mediaTimer, FALSE);
        (VOID)WhbtBthBeginClose(&ctx->state, TRUE, &mediaHandle);
        WhbtBthCleanup(&ctx->state, (UINT64)file);
    }
    WdfSpinLockRelease(ctx->lock);

    if (cancelMediaBrb) (VOID)WdfRequestCancelSentRequest(ctx->mediaWriteReq);
    if (eventReq) WdfRequestComplete(eventReq, STATUS_CANCELLED);
    if (readReq) WdfRequestComplete(readReq, STATUS_CANCELLED);
    if (openReq) WdfRequestComplete(openReq, STATUS_CANCELLED);
    if (mediaReq) WdfRequestComplete(mediaReq, STATUS_CANCELLED);
    if (mediaHandle) BthCloseHandleAsync(ctx, TRUE, mediaHandle);
}

static VOID BthHandleOpenChannel(_In_ BTH_CONTEXT* ctx, _In_ WDFREQUEST request,
                                 _In_ BOOLEAN isMedia)
{
    ULONG queued = 0;
    NTSTATUS status;
    struct _BRB_L2CA_OPEN_CHANNEL* brb;
    WDFREQUEST brbReq;

    WdfSpinLockAcquire(ctx->lock);
    WdfIoQueueGetState(ctx->openQueue, &queued, NULL);
    if (queued) {
        status = STATUS_DEVICE_BUSY;
    } else {
        status = BthMapResult(WhbtBthBeginOpenOut(&ctx->state, isMedia));
        if (NT_SUCCESS(status)) {
            status = WdfRequestForwardToIoQueue(request, ctx->openQueue);
            if (NT_SUCCESS(status)) {
                ctx->openWaitIsMedia = isMedia;
            } else {
                (VOID)WhbtBthCompleteOpen(&ctx->state, isMedia, FALSE, 0, 0);
            }
        }
    }
    WdfSpinLockRelease(ctx->lock);

    if (!NT_SUCCESS(status)) {
        WdfRequestComplete(request, status);
        return;
    }

    brb = isMedia ? &ctx->mediaOpenBrb : &ctx->sigOpenBrb;
    brbReq = isMedia ? ctx->mediaOpenReq : ctx->sigOpenReq;
    RtlZeroMemory(brb, sizeof(*brb));
    ctx->bthIf.BthInitializeBrb((PBRB)brb, BRB_L2CA_OPEN_CHANNEL);
    BthFillChannelConfig(ctx, isMedia, brb);
    brb->Psm = WHBT_AVDTP_PSM;

    status = BthSendBrbAsync(ctx, brbReq, brb, BthOpenComplete, (WDFCONTEXT)(ULONG_PTR)isMedia);
    if (status != STATUS_PENDING) {
        WDFREQUEST pending = NULL;
        WDFREQUEST eventReq = NULL;
        WHBT_STATUS snapshot;
        WdfSpinLockAcquire(ctx->lock);
        (VOID)WhbtBthCompleteOpen(&ctx->state, isMedia, FALSE, 0, 0);
        pending = BthTakeQueue(ctx->openQueue);
        BthNotifyEventLocked(ctx, &eventReq, &snapshot);
        WdfSpinLockRelease(ctx->lock);
        if (pending) WdfRequestComplete(pending, NT_SUCCESS(status) ? STATUS_UNSUCCESSFUL : status);
        if (eventReq) BthCompleteEventRequest(eventReq, &snapshot);
    }
}

static VOID BthHandleSendSignal(_In_ BTH_CONTEXT* ctx, _In_ WDFREQUEST request,
                                _In_ const UINT8* payload, _In_ UINT16 length)
{
    UINT64 handle = 0;
    WDF_OBJECT_ATTRIBUTES attrs;
    WDFREQUEST brbReq = NULL;
    BTH_SIG_WRITE_CTX* write;
    NTSTATUS status;

    if (InterlockedIncrement(&ctx->sigWritesInFlight) > WHBT_MAX_SIG_WRITES) {
        InterlockedDecrement(&ctx->sigWritesInFlight);
        WdfRequestComplete(request, STATUS_DEVICE_BUSY);
        return;
    }

    WdfSpinLockAcquire(ctx->lock);
    if (ctx->state.device.powered && ctx->state.signal.phase == WhbtChanOpen) {
        handle = ctx->state.signal.handle;
    }
    WdfSpinLockRelease(ctx->lock);

    if (!handle) {
        InterlockedDecrement(&ctx->sigWritesInFlight);
        WdfRequestComplete(request, STATUS_DEVICE_NOT_READY);
        return;
    }

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attrs, BTH_SIG_WRITE_CTX);
    attrs.ParentObject = ctx->device;
    status = WdfRequestCreate(&attrs, ctx->target, &brbReq);
    if (!NT_SUCCESS(status)) {
        InterlockedDecrement(&ctx->sigWritesInFlight);
        WdfRequestComplete(request, status);
        return;
    }

    write = BthSigWriteCtx(brbReq);
    RtlCopyMemory(write->data, payload, length);
    RtlZeroMemory(&write->brb, sizeof(write->brb));
    ctx->bthIf.BthInitializeBrb((PBRB)&write->brb, BRB_L2CA_ACL_TRANSFER);
    write->brb.BtAddress = ctx->remoteAddr;
    write->brb.ChannelHandle = (L2CAP_CHANNEL_HANDLE)(ULONG_PTR)handle;
    write->brb.TransferFlags = ACL_TRANSFER_DIRECTION_OUT;
    write->brb.Buffer = write->data;
    write->brb.BufferSize = length;
    write->brb.BufferMDL = NULL;

    BthFormatBrb(brbReq, &write->brb);
    WdfRequestSetCompletionRoutine(brbReq, BthSigWriteComplete, ctx);
    if (!WdfRequestSend(brbReq, ctx->target, WDF_NO_SEND_OPTIONS)) {
        status = WdfRequestGetStatus(brbReq);
        WdfObjectDelete(brbReq);
        InterlockedDecrement(&ctx->sigWritesInFlight);
        WdfRequestComplete(request, status);
        return;
    }
    WdfRequestComplete(request, STATUS_SUCCESS);
}

static VOID BthHandleSendMedia(_In_ BTH_CONTEXT* ctx, _In_ WDFREQUEST request,
                               _In_ UINT64 token, _In_ const UINT8* payload, _In_ UINT16 length)
{
    UINT64 handle = 0;
    NTSTATUS status;
    ULONG queued = 0;

    WdfSpinLockAcquire(ctx->lock);
    WdfIoQueueGetState(ctx->mediaQueue, &queued, NULL);
    if (queued || ctx->mediaBrbBusy) {
        status = STATUS_DEVICE_BUSY;
    } else {
        status = BthMapResult(WhbtBthBeginMedia(&ctx->state, token));
        if (NT_SUCCESS(status)) {
            status = WdfRequestForwardToIoQueue(request, ctx->mediaQueue);
            if (NT_SUCCESS(status)) {
                handle = ctx->state.media.handle;
                ctx->mediaBrbBusy = TRUE;
                RtlCopyMemory(ctx->mediaTxBuf, payload, length);
                ctx->mediaDeadline = KeQueryInterruptTime() + WHBT_LAB_TIMEOUT_MS * 10000ull;
                WdfTimerStart(ctx->mediaTimer, WDF_REL_TIMEOUT_IN_MS(WHBT_LAB_TIMEOUT_MS));
            } else {
                (VOID)WhbtBthFinishMedia(&ctx->state, token);
            }
        }
    }
    WdfSpinLockRelease(ctx->lock);

    if (!NT_SUCCESS(status)) {
        WdfRequestComplete(request, status);
        return;
    }

    RtlZeroMemory(&ctx->mediaWriteBrb, sizeof(ctx->mediaWriteBrb));
    ctx->bthIf.BthInitializeBrb((PBRB)&ctx->mediaWriteBrb, BRB_L2CA_ACL_TRANSFER);
    ctx->mediaWriteBrb.BtAddress = ctx->remoteAddr;
    ctx->mediaWriteBrb.ChannelHandle = (L2CAP_CHANNEL_HANDLE)(ULONG_PTR)handle;
    ctx->mediaWriteBrb.TransferFlags = ACL_TRANSFER_DIRECTION_OUT;
    ctx->mediaWriteBrb.Buffer = ctx->mediaTxBuf;
    ctx->mediaWriteBrb.BufferSize = length;
    ctx->mediaWriteBrb.BufferMDL = NULL;

    status = BthSendBrbAsync(ctx, ctx->mediaWriteReq, &ctx->mediaWriteBrb,
                             BthMediaWriteComplete, ctx);
    if (status != STATUS_PENDING) {
        WDFREQUEST pending = NULL;
        WdfSpinLockAcquire(ctx->lock);
        ctx->mediaBrbBusy = FALSE;
        (VOID)WhbtBthFinishMedia(&ctx->state, token);
        WdfTimerStop(ctx->mediaTimer, FALSE);
        pending = BthTakeQueue(ctx->mediaQueue);
        WdfSpinLockRelease(ctx->lock);
        if (pending) WdfRequestComplete(pending, NT_SUCCESS(status) ? STATUS_SUCCESS : status);
    }
}

void BthControl(WDFQUEUE queue, WDFREQUEST request, size_t output, size_t input, ULONG code)
{
    BTH_CONTEXT* ctx = BthContext(WdfIoQueueGetDevice(queue));
    WDFFILEOBJECT file = WdfRequestGetFileObject(request);
    WHBT_REQUEST header = {0};
    void* buffer = NULL;
    size_t retrieved = 0;
    size_t returned = 0;
    NTSTATUS status = STATUS_ACCESS_DENIED;

    if (!file || WdfRequestGetRequestorMode(request) != UserMode) {
        WdfRequestComplete(request, STATUS_ACCESS_DENIED);
        return;
    }
    if (METHOD_FROM_CTL_CODE(code) != METHOD_BUFFERED) {
        WdfRequestComplete(request, STATUS_INVALID_DEVICE_REQUEST);
        return;
    }
    status = WdfRequestRetrieveInputBuffer(request, sizeof(WHBT_REQUEST), &buffer, &retrieved);
    if (NT_SUCCESS(status) && retrieved < input) status = STATUS_INVALID_BUFFER_SIZE;
    if (!NT_SUCCESS(status)) {
        WdfRequestComplete(request, status);
        return;
    }

    if (code == WHBT_LAB_WAIT || code == WHBT_LAB_COMPLETE ||
        code == WHBT_LAB_CANCEL || code == WHBT_LAB_TRANSFER) {
        WdfRequestComplete(request, STATUS_INVALID_DEVICE_REQUEST);
        return;
    }

    WdfSpinLockAcquire(ctx->lock);
    if (!ctx->state.device.powered) {
        status = ctx->state.device.removed ? STATUS_DEVICE_REMOVED : STATUS_DEVICE_NOT_READY;
    } else {
        status = BthMapResult(WhbtValidate(&ctx->state.device.binding, (UINT64)file,
                                           ctx->state.device.owner_access, code,
                                           buffer, input, output, &header));
    }

    if (NT_SUCCESS(status)) {
        if (code == WHBT_QUERY) {
            WHBT_STATUS st;
            WhbtBthFillStatus(&ctx->state, &st, FALSE);
            WdfSpinLockRelease(ctx->lock);
            BthCompleteEventRequest(request, &st);
            return;
        }
        if (code == WHBT_WAIT_EVENT) {
            ULONG queued = 0;
            if (ctx->state.status_dirty) {
                WHBT_STATUS st;
                WhbtBthFillStatus(&ctx->state, &st, TRUE);
                WdfSpinLockRelease(ctx->lock);
                BthCompleteEventRequest(request, &st);
                return;
            }
            WdfIoQueueGetState(ctx->eventQueue, &queued, NULL);
            if (queued) {
                status = STATUS_DEVICE_BUSY;
            } else {
                status = WdfRequestForwardToIoQueue(request, ctx->eventQueue);
                if (NT_SUCCESS(status)) {
                    WdfSpinLockRelease(ctx->lock);
                    return;
                }
            }
        } else if (code == WHBT_READ_SIGNAL) {
            UINT8 sdu[WHBT_MAX_SIGNAL];
            WHBT_RESULT pop = WhbtBthPopSignal(&ctx->state, sdu, sizeof(sdu), &returned);
            if (pop == WhbtOk) {
                WdfSpinLockRelease(ctx->lock);
                if (returned > output) {
                    WdfRequestComplete(request, STATUS_INVALID_BUFFER_SIZE);
                } else {
                    void* outBuf = NULL;
                    status = WdfRequestRetrieveOutputBuffer(request, returned, &outBuf, NULL);
                    if (NT_SUCCESS(status)) {
                        RtlCopyMemory(outBuf, sdu, returned);
                        WdfRequestCompleteWithInformation(request, STATUS_SUCCESS, returned);
                    } else {
                        WdfRequestComplete(request, status);
                    }
                }
                return;
            }
            if (pop == WhbtEmpty) {
                ULONG queued = 0;
                WdfIoQueueGetState(ctx->sigReadQueue, &queued, NULL);
                if (queued) {
                    status = STATUS_DEVICE_BUSY;
                } else {
                    status = WdfRequestForwardToIoQueue(request, ctx->sigReadQueue);
                    if (NT_SUCCESS(status)) {
                        WdfSpinLockRelease(ctx->lock);
                        return;
                    }
                }
            } else {
                status = BthMapResult(pop);
            }
        } else if (code == WHBT_OPEN_SIGNAL || code == WHBT_OPEN_MEDIA) {
            WdfSpinLockRelease(ctx->lock);
            BthHandleOpenChannel(ctx, request, code == WHBT_OPEN_MEDIA ? TRUE : FALSE);
            return;
        } else if (code == WHBT_CLOSE_SIGNAL || code == WHBT_CLOSE_MEDIA) {
            UINT64 sigHandle = 0;
            UINT64 mediaHandle = 0;
            WDFREQUEST mediaReq = NULL;
            WDFREQUEST readReq = NULL;
            WDFREQUEST eventReq = NULL;
            WHBT_STATUS snapshot;
            BOOLEAN cancelMediaBrb = FALSE;

            if (code == WHBT_CLOSE_MEDIA) {
                (VOID)WhbtBthBeginClose(&ctx->state, TRUE, &mediaHandle);
                mediaReq = BthTakeQueue(ctx->mediaQueue);
                cancelMediaBrb = ctx->mediaBrbBusy;
                WdfTimerStop(ctx->mediaTimer, FALSE);
            } else {
                (VOID)WhbtBthBeginClose(&ctx->state, TRUE, &mediaHandle);
                (VOID)WhbtBthBeginClose(&ctx->state, FALSE, &sigHandle);
                mediaReq = BthTakeQueue(ctx->mediaQueue);
                readReq = BthTakeQueue(ctx->sigReadQueue);
                cancelMediaBrb = ctx->mediaBrbBusy;
                WdfTimerStop(ctx->mediaTimer, FALSE);
            }
            BthNotifyEventLocked(ctx, &eventReq, &snapshot);
            WdfSpinLockRelease(ctx->lock);

            if (cancelMediaBrb) (VOID)WdfRequestCancelSentRequest(ctx->mediaWriteReq);
            if (mediaReq) WdfRequestComplete(mediaReq, STATUS_CANCELLED);
            if (readReq) WdfRequestComplete(readReq, STATUS_CANCELLED);
            if (eventReq) BthCompleteEventRequest(eventReq, &snapshot);
            if (mediaHandle) BthCloseHandleAsync(ctx, TRUE, mediaHandle);
            if (sigHandle) BthCloseHandleAsync(ctx, FALSE, sigHandle);
            WdfRequestComplete(request, STATUS_SUCCESS);
            return;
        } else if (code == WHBT_SEND_SIGNAL) {
            UINT8 copy[WHBT_MAX_SIGNAL];
            RtlCopyMemory(copy, (const UINT8*)buffer + header.offset, header.length);
            WdfSpinLockRelease(ctx->lock);
            BthHandleSendSignal(ctx, request, copy, header.length);
            return;
        } else if (code == WHBT_SEND_MEDIA) {
            const UINT8* payload = (const UINT8*)buffer + header.offset;
            WdfSpinLockRelease(ctx->lock);
            BthHandleSendMedia(ctx, request, header.token, payload, header.length);
            return;
        } else if (code == WHBT_CANCEL) {
            WDFREQUEST mediaReq = NULL;
            BOOLEAN cancelBrb = FALSE;
            if (ctx->state.media_in_flight && header.token == ctx->state.active_media_token) {
                mediaReq = BthTakeQueue(ctx->mediaQueue);
                cancelBrb = ctx->mediaBrbBusy;
                WdfTimerStop(ctx->mediaTimer, FALSE);
                status = mediaReq ? STATUS_SUCCESS : STATUS_NOT_FOUND;
            } else {
                status = STATUS_NOT_FOUND;
            }
            WdfSpinLockRelease(ctx->lock);
            if (cancelBrb) (VOID)WdfRequestCancelSentRequest(ctx->mediaWriteReq);
            if (mediaReq) WdfRequestComplete(mediaReq, STATUS_CANCELLED);
            WdfRequestComplete(request, status);
            return;
        }
    }
    WdfSpinLockRelease(ctx->lock);
    WdfRequestCompleteWithInformation(request, status, returned);
}

static NTSTATUS BthCreateManualQueue(_In_ WDFDEVICE device,
                                     _In_opt_ PFN_WDF_IO_QUEUE_IO_CANCELED_ON_QUEUE onCancel,
                                     _Out_ WDFQUEUE* outQueue)
{
    WDF_IO_QUEUE_CONFIG cfg;
    WDF_IO_QUEUE_CONFIG_INIT(&cfg, WdfIoQueueDispatchManual);
    cfg.PowerManaged = WdfFalse;
    cfg.EvtIoCanceledOnQueue = onCancel;
    return WdfIoQueueCreate(device, &cfg, WDF_NO_OBJECT_ATTRIBUTES, outQueue);
}

static NTSTATUS BthCreateBrbRequest(_In_ WDFDEVICE device, _In_ WDFIOTARGET target,
                                    _Out_ WDFREQUEST* outReq)
{
    WDF_OBJECT_ATTRIBUTES attrs;
    WDF_OBJECT_ATTRIBUTES_INIT(&attrs);
    attrs.ParentObject = device;
    return WdfRequestCreate(&attrs, target, outReq);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING path)
{
    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config, BthDeviceAdd);
    config.DriverPoolTag = WHBT_BTH_POOL_TAG;
    return WdfDriverCreate(driver, path, WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
}

NTSTATUS BthDeviceAdd(WDFDRIVER driver, PWDFDEVICE_INIT init)
{
    WDF_PNPPOWER_EVENT_CALLBACKS power;
    WDF_FILEOBJECT_CONFIG files;
    WDF_OBJECT_ATTRIBUTES attrs;
    WDF_DEVICE_PNP_CAPABILITIES pnpCaps;
    WDF_IO_QUEUE_CONFIG queueCfg;
    WDF_TIMER_CONFIG timerCfg;
    WDFDEVICE device;
    BTH_CONTEXT* ctx;
    NTSTATUS status;
    UNREFERENCED_PARAMETER(driver);

    WdfDeviceInitSetDeviceType(init, WHBT_DEVICE_TYPE);
    WdfDeviceInitSetCharacteristics(init, FILE_DEVICE_SECURE_OPEN, TRUE);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&power);
    power.EvtDevicePrepareHardware = BthPrepareHardware;
    power.EvtDeviceD0Entry = BthPowerUp;
    power.EvtDeviceD0Exit = BthPowerDown;
    power.EvtDeviceSurpriseRemoval = BthRemoved;
    WdfDeviceInitSetPnpPowerEventCallbacks(init, &power);

    WDF_FILEOBJECT_CONFIG_INIT(&files, BthFileCreate, WDF_NO_EVENT_CALLBACK, BthFileCleanup);
    files.AutoForwardCleanupClose = WdfFalse;
    WdfDeviceInitSetFileObjectConfig(init, &files, WDF_NO_OBJECT_ATTRIBUTES);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attrs, BTH_CONTEXT);
    status = WdfDeviceCreate(&init, &attrs, &device);
    if (!NT_SUCCESS(status)) return status;

    WDF_DEVICE_PNP_CAPABILITIES_INIT(&pnpCaps);
    pnpCaps.SurpriseRemovalOK = WdfTrue;
    WdfDeviceSetPnpCapabilities(device, &pnpCaps);

    ctx = BthContext(device);
    ctx->device = device;
    ctx->target = WdfDeviceGetIoTarget(device);

    WDF_OBJECT_ATTRIBUTES_INIT(&attrs);
    attrs.ParentObject = device;
    status = WdfSpinLockCreate(&attrs, &ctx->lock);
    if (!NT_SUCCESS(status)) return status;

    status = BthCreateManualQueue(device, NULL, &ctx->eventQueue);
    if (NT_SUCCESS(status)) status = BthCreateManualQueue(device, NULL, &ctx->sigReadQueue);
    if (NT_SUCCESS(status)) status = BthCreateManualQueue(device, NULL, &ctx->openQueue);
    if (NT_SUCCESS(status)) status = BthCreateManualQueue(device, BthMediaCanceled, &ctx->mediaQueue);
    if (!NT_SUCCESS(status)) return status;

    WDF_TIMER_CONFIG_INIT(&timerCfg, BthMediaTimeout);
    timerCfg.AutomaticSerialization = FALSE;
    status = WdfTimerCreate(&timerCfg, &attrs, &ctx->mediaTimer);
    if (!NT_SUCCESS(status)) return status;

    status = BthCreateBrbRequest(device, ctx->target, &ctx->sigOpenReq);
    if (NT_SUCCESS(status)) status = BthCreateBrbRequest(device, ctx->target, &ctx->mediaOpenReq);
    if (NT_SUCCESS(status)) status = BthCreateBrbRequest(device, ctx->target, &ctx->sigCloseReq);
    if (NT_SUCCESS(status)) status = BthCreateBrbRequest(device, ctx->target, &ctx->mediaCloseReq);
    if (NT_SUCCESS(status)) status = BthCreateBrbRequest(device, ctx->target, &ctx->sigReadReq);
    if (NT_SUCCESS(status)) status = BthCreateBrbRequest(device, ctx->target, &ctx->mediaWriteReq);
    if (!NT_SUCCESS(status)) return status;

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queueCfg, WdfIoQueueDispatchSequential);
    queueCfg.PowerManaged = WdfTrue;
    queueCfg.EvtIoDeviceControl = BthControl;
    status = WdfIoQueueCreate(device, &queueCfg, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    if (!NT_SUCCESS(status)) return status;

    return WdfDeviceCreateDeviceInterface(device, &WHBT_BTH_INTERFACE, NULL);
}

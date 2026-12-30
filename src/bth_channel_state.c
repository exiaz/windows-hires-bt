#include "bth_channel_state.h"

static void WhbtBthSyncBinding(WHBT_BTH_STATE* state)
{
    if (!state->device.binding.owner_file) return;
    if (state->signal.phase == WhbtChanOpen) {
        state->device.binding.signal_cid = state->signal.cid;
        state->device.binding.signal_mtu = state->signal.tx_mtu;
    } else {
        state->device.binding.signal_cid = 0;
        state->device.binding.signal_mtu = 0;
    }
    if (state->signal.phase == WhbtChanOpen && state->media.phase == WhbtChanOpen) {
        state->device.binding.media_cid = state->media.cid;
        state->device.binding.media_mtu = state->media.tx_mtu;
        state->device.binding.streaming = 1;
    } else {
        state->device.binding.media_cid = 0;
        state->device.binding.media_mtu = 0;
        state->device.binding.streaming = 0;
    }
}

static void WhbtBthClearRing(WHBT_BTH_STATE* state)
{
    state->ring_head = 0;
    state->ring_count = 0;
}

static void WhbtBthResetChannel(WHBT_BTH_CHANNEL* ch)
{
    ch->phase = WhbtChanClosed;
    ch->handle = 0;
    ch->cid = 0;
    ch->tx_mtu = 0;
}

WHBT_RESULT WhbtBthPowerUp(WHBT_BTH_STATE* state)
{
    if (!state) return WhbtBadHeader;
    return WhbtPowerUp(&state->device);
}

void WhbtBthPowerDown(WHBT_BTH_STATE* state, BOOLEAN removed)
{
    if (!state) return;
    WhbtPowerDown(&state->device, removed);
    WhbtBthResetChannel(&state->media);
    WhbtBthResetChannel(&state->signal);
    WhbtBthClearRing(state);
    state->last_media_token = 0;
    state->active_media_token = 0;
    state->media_in_flight = FALSE;
    state->status_dirty = FALSE;
}

WHBT_RESULT WhbtBthOpen(WHBT_BTH_STATE* state, UINT64 file, UINT32 desired)
{
    WHBT_RESULT result;
    if (!state) return WhbtBadHeader;
    result = WhbtOpen(&state->device, file, desired);
    if (result != WhbtOk) return result;
    state->last_media_token = 0;
    state->active_media_token = 0;
    state->media_in_flight = FALSE;
    WhbtBthSyncBinding(state);
    state->status_dirty = (state->signal.phase == WhbtChanOpen ||
                           state->media.phase == WhbtChanOpen) ? TRUE : FALSE;
    return WhbtOk;
}

void WhbtBthCleanup(WHBT_BTH_STATE* state, UINT64 file)
{
    if (!state) return;
    if (state->device.binding.owner_file == file) {
        state->last_media_token = 0;
        state->active_media_token = 0;
        state->media_in_flight = FALSE;
        state->status_dirty = FALSE;
        WhbtBthClearRing(state);
    }
    WhbtCleanup(&state->device, file);
}

WHBT_RESULT WhbtBthBeginOpenOut(WHBT_BTH_STATE* state, BOOLEAN is_media)
{
    WHBT_BTH_CHANNEL* ch;
    if (!state) return WhbtBadHeader;
    if (!state->device.powered) return WhbtNotReady;
    if (is_media && state->signal.phase != WhbtChanOpen) return WhbtNotReady;
    ch = is_media ? &state->media : &state->signal;
    if (ch->phase != WhbtChanClosed || ch->handle) return WhbtBusy;
    ch->phase = WhbtChanOpeningOut;
    return WhbtOk;
}

WHBT_RESULT WhbtBthBeginOpenIn(WHBT_BTH_STATE* state, BOOLEAN* is_media)
{
    if (!state || !is_media) return WhbtBadHeader;
    *is_media = FALSE;
    if (!state->device.powered) return WhbtNotReady;
    if (state->signal.phase == WhbtChanClosed && !state->signal.handle) {
        state->signal.phase = WhbtChanOpeningIn;
        *is_media = FALSE;
        return WhbtOk;
    }
    if (state->signal.phase == WhbtChanOpen &&
        state->media.phase == WhbtChanClosed && !state->media.handle) {
        state->media.phase = WhbtChanOpeningIn;
        *is_media = TRUE;
        return WhbtOk;
    }
    return WhbtBusy;
}

WHBT_RESULT WhbtBthCompleteOpen(WHBT_BTH_STATE* state, BOOLEAN is_media,
                                BOOLEAN success, UINT64 handle, UINT16 tx_mtu)
{
    WHBT_BTH_CHANNEL* ch;
    UINT16 max_mtu;
    if (!state) return WhbtBadHeader;
    ch = is_media ? &state->media : &state->signal;
    if (ch->phase != WhbtChanOpeningOut && ch->phase != WhbtChanOpeningIn)
        return WhbtNotReady;
    if (!success || !state->device.powered || !handle || tx_mtu < WHBT_L2CAP_MIN_MTU ||
        (is_media && state->signal.phase != WhbtChanOpen)) {
        WhbtBthResetChannel(ch);
        WhbtBthSyncBinding(state);
        state->status_dirty = TRUE;
        return (!state->device.powered) ? WhbtNotReady : WhbtFailed;
    }
    max_mtu = is_media ? (UINT16)WHBT_MAX_MEDIA : (UINT16)WHBT_MAX_SIGNAL;
    if (tx_mtu > max_mtu) tx_mtu = max_mtu;
    ch->generation++;
    ch->phase = WhbtChanOpen;
    ch->handle = handle;
    ch->tx_mtu = tx_mtu;
    ch->cid = (UINT16)((is_media ? WHBT_CID_MEDIA_BASE : WHBT_CID_SIGNAL_BASE) +
                       (ch->generation & 0x0Fu));
    WhbtBthSyncBinding(state);
    state->status_dirty = TRUE;
    return WhbtOk;
}

BOOLEAN WhbtBthBeginClose(WHBT_BTH_STATE* state, BOOLEAN is_media, UINT64* handle)
{
    WHBT_BTH_CHANNEL* ch;
    if (handle) *handle = 0;
    if (!state) return FALSE;
    ch = is_media ? &state->media : &state->signal;
    if (!ch->handle && ch->phase == WhbtChanClosed) return FALSE;
    if (handle) *handle = ch->handle;
    WhbtBthResetChannel(ch);
    if (is_media) {
        state->media_in_flight = FALSE;
        state->active_media_token = 0;
    } else {
        WhbtBthClearRing(state);
    }
    WhbtBthSyncBinding(state);
    state->status_dirty = TRUE;
    return (handle && *handle != 0) ? TRUE : FALSE;
}

BOOLEAN WhbtBthChannelClosed(WHBT_BTH_STATE* state, BOOLEAN is_media, UINT64 handle,
                             UINT64* cascade_media_handle)
{
    WHBT_BTH_CHANNEL* ch;
    if (cascade_media_handle) *cascade_media_handle = 0;
    if (!state) return FALSE;
    ch = is_media ? &state->media : &state->signal;
    if (handle && ch->handle != handle) return FALSE;
    if (ch->phase == WhbtChanClosed && !ch->handle) return FALSE;

    WhbtBthResetChannel(ch);
    if (is_media) {
        state->media_in_flight = FALSE;
        state->active_media_token = 0;
    } else {
        WhbtBthClearRing(state);
        if (state->media.handle || state->media.phase != WhbtChanClosed) {
            if (cascade_media_handle) *cascade_media_handle = state->media.handle;
            WhbtBthResetChannel(&state->media);
            state->media_in_flight = FALSE;
            state->active_media_token = 0;
        }
    }
    WhbtBthSyncBinding(state);
    state->status_dirty = TRUE;
    return TRUE;
}

WHBT_RESULT WhbtBthPushSignal(WHBT_BTH_STATE* state, const void* data, size_t size)
{
    UINT8 tail;
    if (!state || !data) return WhbtBadHeader;
    if (state->signal.phase != WhbtChanOpen) return WhbtNotReady;
    if (size < 2 || size > WHBT_MAX_SIGNAL) return WhbtBadPacket;
    if (state->ring_count >= WHBT_SIGNAL_RING_CAP) {
        state->ring_dropped++;
        return WhbtBusy;
    }
    tail = (UINT8)((state->ring_head + state->ring_count) % WHBT_SIGNAL_RING_CAP);
    state->ring[tail].length = (UINT16)size;
    RtlCopyMemory(state->ring[tail].data, data, size);
    state->ring_count++;
    return WhbtOk;
}

WHBT_RESULT WhbtBthPopSignal(WHBT_BTH_STATE* state, void* out, size_t output_size,
                             size_t* returned)
{
    WHBT_SIGNAL_SLOT* slot;
    if (returned) *returned = 0;
    if (!state || !out || !returned) return WhbtBadHeader;
    if (!state->ring_count) return WhbtEmpty;
    slot = &state->ring[state->ring_head];
    if (slot->length > output_size) return WhbtBadSize;
    RtlCopyMemory(out, slot->data, slot->length);
    *returned = slot->length;
    state->ring_head = (UINT8)((state->ring_head + 1u) % WHBT_SIGNAL_RING_CAP);
    state->ring_count--;
    return WhbtOk;
}

WHBT_RESULT WhbtBthBeginMedia(WHBT_BTH_STATE* state, UINT64 token)
{
    if (!state || !token) return WhbtBadHeader;
    if (!state->device.powered || state->media.phase != WhbtChanOpen ||
        state->device.binding.streaming != 1)
        return WhbtNotReady;
    if (state->media_in_flight) return WhbtBusy;
    if (token <= state->last_media_token) return WhbtStale;
    state->media_in_flight = TRUE;
    state->last_media_token = token;
    state->active_media_token = token;
    return WhbtOk;
}

BOOLEAN WhbtBthFinishMedia(WHBT_BTH_STATE* state, UINT64 token)
{
    if (!state || !state->media_in_flight) return FALSE;
    if (token && state->active_media_token != token) return FALSE;
    state->media_in_flight = FALSE;
    state->active_media_token = 0;
    return TRUE;
}

void WhbtBthFillStatus(WHBT_BTH_STATE* state, WHBT_STATUS* status, BOOLEAN consume_dirty)
{
    if (!state || !status) return;
    RtlZeroMemory(status, sizeof(*status));
    status->version = WHBT_VERSION;
    status->size = sizeof(*status);
    status->session = state->device.binding.session;
    status->pending_token = (state->media_in_flight && state->device.binding.media_cid)
        ? state->active_media_token : 0;
    status->signal_cid = state->device.binding.signal_cid;
    status->signal_mtu = state->device.binding.signal_mtu;
    status->media_cid = state->device.binding.media_cid;
    status->media_mtu = state->device.binding.media_mtu;
    if (consume_dirty) state->status_dirty = FALSE;
}

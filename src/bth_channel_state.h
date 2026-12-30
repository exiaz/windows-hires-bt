#pragma once

#include "driver_lifecycle.h"

#define WHBT_SIGNAL_RING_CAP 16u
#define WHBT_CID_SIGNAL_BASE 0x0040u
#define WHBT_CID_MEDIA_BASE  0x0050u
#define WHBT_L2CAP_MIN_MTU   48u

typedef enum WHBT_CHAN_PHASE {
    WhbtChanClosed = 0,
    WhbtChanOpeningOut,
    WhbtChanOpeningIn,
    WhbtChanOpen,
    WhbtChanClosing
} WHBT_CHAN_PHASE;

typedef struct WHBT_SIGNAL_SLOT {
    UINT16 length;
    UINT8 data[WHBT_MAX_SIGNAL];
} WHBT_SIGNAL_SLOT;

typedef struct WHBT_BTH_CHANNEL {
    WHBT_CHAN_PHASE phase;
    UINT64 handle;
    UINT16 cid;
    UINT16 tx_mtu;
    UINT16 generation;
} WHBT_BTH_CHANNEL;

// Zero-initialize once per device. The caller serializes all transitions.
typedef struct WHBT_BTH_STATE {
    WHBT_DEVICE device;
    WHBT_BTH_CHANNEL signal;
    WHBT_BTH_CHANNEL media;
    WHBT_SIGNAL_SLOT ring[WHBT_SIGNAL_RING_CAP];
    UINT8 ring_head;
    UINT8 ring_count;
    UINT32 ring_dropped;
    UINT64 last_media_token;
    UINT64 active_media_token;
    BOOLEAN status_dirty;
    BOOLEAN media_in_flight;
} WHBT_BTH_STATE;

#ifdef __cplusplus
extern "C" {
#endif

WHBT_RESULT WhbtBthPowerUp(WHBT_BTH_STATE* state);
void WhbtBthPowerDown(WHBT_BTH_STATE* state, BOOLEAN removed);
WHBT_RESULT WhbtBthOpen(WHBT_BTH_STATE* state, UINT64 file, UINT32 desired);
void WhbtBthCleanup(WHBT_BTH_STATE* state, UINT64 file);

// Outbound/inbound L2CAP channel lifecycle on PSM 0x0019.
WHBT_RESULT WhbtBthBeginOpenOut(WHBT_BTH_STATE* state, BOOLEAN is_media);
WHBT_RESULT WhbtBthBeginOpenIn(WHBT_BTH_STATE* state, BOOLEAN* is_media);
WHBT_RESULT WhbtBthCompleteOpen(WHBT_BTH_STATE* state, BOOLEAN is_media,
                                BOOLEAN success, UINT64 handle, UINT16 tx_mtu);
BOOLEAN WhbtBthBeginClose(WHBT_BTH_STATE* state, BOOLEAN is_media, UINT64* handle);
BOOLEAN WhbtBthChannelClosed(WHBT_BTH_STATE* state, BOOLEAN is_media, UINT64 handle,
                             UINT64* cascade_media_handle);

// Bounded incoming AVDTP signaling SDU queue.
WHBT_RESULT WhbtBthPushSignal(WHBT_BTH_STATE* state, const void* data, size_t size);
WHBT_RESULT WhbtBthPopSignal(WHBT_BTH_STATE* state, void* out, size_t output_size,
                             size_t* returned);

// Single in-flight async media transfer token tracking.
WHBT_RESULT WhbtBthBeginMedia(WHBT_BTH_STATE* state, UINT64 token);
BOOLEAN WhbtBthFinishMedia(WHBT_BTH_STATE* state, UINT64 token);

// Populate a validated 32-byte ABI v1 WHBT_STATUS snapshot.
void WhbtBthFillStatus(WHBT_BTH_STATE* state, WHBT_STATUS* status, BOOLEAN consume_dirty);

#ifdef __cplusplus
}
#endif

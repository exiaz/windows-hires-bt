#pragma once

#include "driver_contract.h"

// Zero-initialize once per device. The caller serializes all transitions.
typedef struct WHBT_DEVICE {
    WHBT_BINDING binding;
    UINT64 generation;
    UINT32 owner_access;
    BOOLEAN powered;
    BOOLEAN removed;
} WHBT_DEVICE;

#ifdef __cplusplus
extern "C" {
#endif

WHBT_RESULT WhbtPowerUp(WHBT_DEVICE* device);
void WhbtPowerDown(WHBT_DEVICE* device, BOOLEAN removed);
WHBT_RESULT WhbtOpen(WHBT_DEVICE* device, UINT64 file, UINT32 desired);
void WhbtCleanup(WHBT_DEVICE* device, UINT64 file);

// Input and output share the METHOD_BUFFERED system buffer.
WHBT_RESULT WhbtDispatch(const WHBT_DEVICE* device, UINT64 file,
                         UINT32 code, void* buffer, size_t input, size_t output,
                         size_t* returned);

#ifdef __cplusplus
}
#endif

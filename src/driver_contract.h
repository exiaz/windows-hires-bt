#pragma once

// Shared Windows ABI v1. All messages are little-endian and pointer-free.
#ifdef _KERNEL_MODE
#include <ntddk.h>
#else
#include <windows.h>
#include <winioctl.h>
#endif

#define WHBT_VERSION 1u
#define WHBT_DEVICE_TYPE 0x8337u
// Private interface for the root-enumerated lab device only.
static const GUID WHBT_LAB_INTERFACE = {0x14bd6cd7, 0xaa5f, 0x486f,
    {0xa3, 0x3c, 0x47, 0x99, 0x78, 0xb4, 0x32, 0x64}};
// Per-instance interface for the BthPort A2DP profile driver.
static const GUID WHBT_BTH_INTERFACE = {0x9d7a4c3e, 0x62b1, 0x4f08,
    {0x8e, 0x54, 0x1c, 0x9b, 0x73, 0xa2, 0x46, 0xd1}};
#define WHBT_QUERY        CTL_CODE(WHBT_DEVICE_TYPE, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS)
#define WHBT_READ_SIGNAL  CTL_CODE(WHBT_DEVICE_TYPE, 0x801, METHOD_BUFFERED, FILE_READ_ACCESS)
#define WHBT_SEND_SIGNAL  CTL_CODE(WHBT_DEVICE_TYPE, 0x802, METHOD_BUFFERED, FILE_WRITE_ACCESS)
#define WHBT_SEND_MEDIA   CTL_CODE(WHBT_DEVICE_TYPE, 0x803, METHOD_BUFFERED, FILE_WRITE_ACCESS)
#define WHBT_CANCEL       CTL_CODE(WHBT_DEVICE_TYPE, 0x804, METHOD_BUFFERED, FILE_WRITE_ACCESS)
#define WHBT_OPEN_SIGNAL  CTL_CODE(WHBT_DEVICE_TYPE, 0x805, METHOD_BUFFERED, FILE_WRITE_ACCESS)
#define WHBT_CLOSE_SIGNAL CTL_CODE(WHBT_DEVICE_TYPE, 0x806, METHOD_BUFFERED, FILE_WRITE_ACCESS)
#define WHBT_OPEN_MEDIA   CTL_CODE(WHBT_DEVICE_TYPE, 0x807, METHOD_BUFFERED, FILE_WRITE_ACCESS)
#define WHBT_CLOSE_MEDIA  CTL_CODE(WHBT_DEVICE_TYPE, 0x808, METHOD_BUFFERED, FILE_WRITE_ACCESS)
#define WHBT_WAIT_EVENT   CTL_CODE(WHBT_DEVICE_TYPE, 0x809, METHOD_BUFFERED, FILE_READ_ACCESS)
// Disconnected lab only. No BthPort channel or Bluetooth radio transfer.
#define WHBT_LAB_WAIT     CTL_CODE(WHBT_DEVICE_TYPE, 0x900, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#define WHBT_LAB_COMPLETE CTL_CODE(WHBT_DEVICE_TYPE, 0x901, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#define WHBT_LAB_CANCEL   CTL_CODE(WHBT_DEVICE_TYPE, 0x902, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#define WHBT_LAB_TRANSFER CTL_CODE(WHBT_DEVICE_TYPE, 0x903, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#define WHBT_LAB_TIMEOUT_MS 2000u
#define WHBT_MAX_SIGNAL 672u
#define WHBT_MAX_MEDIA 1024u

typedef struct WHBT_REQUEST {
    UINT16 version;
    UINT16 reserved;
    UINT32 size;
    UINT64 session;
    UINT64 token;
    UINT32 offset;
    UINT16 length;
    UINT16 remote_cid;
} WHBT_REQUEST;

typedef struct WHBT_STATUS {
    UINT16 version;
    UINT16 reserved;
    UINT32 size;
    UINT64 session;
    UINT64 pending_token;
    UINT16 signal_cid;
    UINT16 signal_mtu;
    UINT16 media_cid;
    UINT16 media_mtu;
} WHBT_STATUS;

C_ASSERT(sizeof(WHBT_REQUEST) == 32);
C_ASSERT(FIELD_OFFSET(WHBT_REQUEST, session) == 8);
C_ASSERT(FIELD_OFFSET(WHBT_REQUEST, offset) == 24);
C_ASSERT(sizeof(WHBT_STATUS) == 32);
C_ASSERT(FIELD_OFFSET(WHBT_STATUS, signal_cid) == 24);

// Trusted dispatch metadata. Never populate this from an IOCTL payload.
// The file must already have passed service authorization at open time.
typedef struct WHBT_BINDING {
    UINT64 owner_file;
    UINT64 session;
    UINT16 signal_cid;
    UINT16 signal_mtu;
    UINT16 media_cid;
    UINT16 media_mtu;
    UINT32 streaming; // Set by the trusted channel state, never by the sender.
} WHBT_BINDING;

typedef enum WHBT_RESULT {
    WhbtOk, WhbtDenied, WhbtUnknownCode, WhbtBadSize, WhbtBadVersion,
    WhbtBadHeader, WhbtWrongSession, WhbtWrongChannel, WhbtBadPacket,
    WhbtBusy, WhbtPending, WhbtStale, WhbtCancelled, WhbtFailed, WhbtEmpty, WhbtNotReady
} WHBT_RESULT;

#ifdef __cplusplus
extern "C" {
#endif

// Validate the complete METHOD_BUFFERED input before writing any output.
// On success, request receives an aligned header copy.
WHBT_RESULT WhbtValidate(const WHBT_BINDING* binding, UINT64 file, UINT32 access,
                         UINT32 code, const void* buffer, size_t input, size_t output,
                         WHBT_REQUEST* request);

#ifdef __cplusplus
}
#endif

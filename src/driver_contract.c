#include "driver_contract.h"

static int WhbtValidRtp(const UINT8* payload, size_t length)
{
    // v1 carries the project's fixed RTP header and complete codec frames.
    return length > 13 && payload[0] == 0x80 && payload[1] == 96 &&
           payload[12] >= 1 && payload[12] <= 15;
}

WHBT_RESULT WhbtValidate(const WHBT_BINDING* binding, UINT64 file, UINT32 access,
                         UINT32 code, const void* buffer, size_t input, size_t output,
                         WHBT_REQUEST* request)
{
    WHBT_REQUEST h;
    UINT32 required;
    const UINT8* payload;
    if (!binding || !file || file != binding->owner_file || !binding->session)
        return WhbtDenied;
    switch (code) {
    case WHBT_LAB_WAIT:
    case WHBT_LAB_COMPLETE:
    case WHBT_LAB_CANCEL:
    case WHBT_LAB_TRANSFER:
        required = FILE_READ_ACCESS | FILE_WRITE_ACCESS;
        break;
    case WHBT_QUERY:
    case WHBT_READ_SIGNAL:
    case WHBT_WAIT_EVENT:
        required = FILE_READ_ACCESS;
        break;
    case WHBT_SEND_SIGNAL:
    case WHBT_SEND_MEDIA:
    case WHBT_CANCEL:
    case WHBT_OPEN_SIGNAL:
    case WHBT_CLOSE_SIGNAL:
    case WHBT_OPEN_MEDIA:
    case WHBT_CLOSE_MEDIA:
        required = FILE_WRITE_ACCESS;
        break;
    default:
        return WhbtUnknownCode;
    }
    if ((access & required) != required) return WhbtDenied;
    if (!buffer || !request || input < sizeof(h) || input > sizeof(h) + WHBT_MAX_MEDIA)
        return WhbtBadSize;
    RtlCopyMemory(&h, buffer, sizeof(h));
    if (h.version != WHBT_VERSION) return WhbtBadVersion;
    if (h.reserved) return WhbtBadHeader;
    if (h.size != input || h.length != input - sizeof(h) ||
        h.offset != (h.length ? sizeof(h) : 0)) return WhbtBadSize;

    if (code == WHBT_LAB_WAIT || code == WHBT_LAB_COMPLETE ||
        code == WHBT_LAB_CANCEL || code == WHBT_LAB_TRANSFER) {
        if (h.session != binding->session) return WhbtWrongSession;
        if (h.remote_cid || !h.token) return WhbtBadHeader;
        if (binding->signal_cid || binding->media_cid || binding->streaming) return WhbtNotReady;
        if (code == WHBT_LAB_TRANSFER) {
            if (output || !h.length) return WhbtBadSize;
            payload = (const UINT8*)buffer + sizeof(h);
            if (!WhbtValidRtp(payload, h.length)) return WhbtBadPacket;
        } else if (code == WHBT_LAB_COMPLETE) {
            if (h.length || (output && (output <= 13 || output > WHBT_MAX_MEDIA)))
                return WhbtBadSize;
        } else if (output || h.length) {
            return WhbtBadSize;
        }
    } else if (code == WHBT_QUERY) {
        if (output < sizeof(WHBT_STATUS)) return WhbtBadSize;
        if (h.session || h.remote_cid || h.token || h.length) return WhbtBadHeader;
    } else if (code == WHBT_WAIT_EVENT) {
        if (h.session != binding->session) return WhbtWrongSession;
        if (output < sizeof(WHBT_STATUS) || h.length) return WhbtBadSize;
        if (h.remote_cid || h.token) return WhbtBadHeader;
    } else if (code == WHBT_OPEN_SIGNAL || code == WHBT_CLOSE_SIGNAL ||
               code == WHBT_OPEN_MEDIA || code == WHBT_CLOSE_MEDIA) {
        if (h.session != binding->session) return WhbtWrongSession;
        if (output || h.length) return WhbtBadSize;
        if (h.token) return WhbtBadHeader;
        if (code == WHBT_CLOSE_MEDIA) {
            if (binding->media_cid < 0x40 || h.remote_cid != binding->media_cid ||
                binding->signal_cid == binding->media_cid)
                return WhbtWrongChannel;
        } else {
            if (h.remote_cid) return WhbtBadHeader;
            if (code == WHBT_OPEN_MEDIA && binding->signal_cid < 0x40)
                return WhbtNotReady;
        }
    } else {
        const int media = code == WHBT_SEND_MEDIA || code == WHBT_CANCEL;
        const UINT16 cid = media ? binding->media_cid : binding->signal_cid;
        const UINT16 mtu = media ? binding->media_mtu : binding->signal_mtu;
        if (h.session != binding->session) return WhbtWrongSession;
        if (cid < 0x40 || h.remote_cid != cid || binding->signal_cid == binding->media_cid)
            return WhbtWrongChannel;
        if (media != (h.token != 0)) return WhbtBadHeader;
        if (code == WHBT_SEND_MEDIA && binding->streaming != 1) return WhbtNotReady;
        if (code == WHBT_READ_SIGNAL) {
            if (!output || h.length) return WhbtBadSize;
        } else if (output) {
            return WhbtBadSize;
        } else if (code == WHBT_CANCEL) {
            if (h.length) return WhbtBadSize;
        } else {
            if (!h.length || h.length > mtu || (!media && h.length > WHBT_MAX_SIGNAL))
                return WhbtBadSize;
            payload = (const UINT8*)buffer + sizeof(h);
            if (media && !WhbtValidRtp(payload, h.length)) return WhbtBadPacket;
            if (!media && h.length < 2) return WhbtBadPacket;
        }
    }
    *request = h;
    return WhbtOk;
}

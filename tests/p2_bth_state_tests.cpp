#include "bth_channel_state.h"
#include "offline_driver.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
int checks = 0;
void check(bool ok, const char* expr, int line) {
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
        std::exit(1);
    }
}
#define CHECK(expr) check((expr), #expr, __LINE__)

constexpr UINT64 owner = 101, other = 102;
constexpr UINT32 rw = FILE_READ_ACCESS | FILE_WRITE_ACCESS;

void check_status_decodes(WHBT_BTH_STATE& st, bool consume, WHBT_STATUS& out) {
    WhbtBthFillStatus(&st, &out, consume ? TRUE : FALSE);
    whbt::Buffer buf(sizeof(WHBT_STATUS));
    std::memcpy(buf.data(), &out, sizeof(out));
    WHBT_STATUS decoded{};
    CHECK(whbt::decode_status(buf, sizeof(out), decoded));
    CHECK(std::memcmp(&decoded, &out, sizeof(out)) == 0);
}

void abi_channel_control_validation() {
    WHBT_BINDING b{owner, 7, 0, 0, 0, 0, 0};
    auto val = [&](UINT32 access, UINT32 code, const whbt::Buffer& bytes, size_t out = 0) {
        WHBT_REQUEST h{};
        return WhbtValidate(&b, owner, access, code, bytes.data(), bytes.size(), out, &h);
    };

    CHECK(val(FILE_WRITE_ACCESS, WHBT_OPEN_SIGNAL, whbt::request(7)) == WhbtOk);
    CHECK(val(FILE_READ_ACCESS, WHBT_OPEN_SIGNAL, whbt::request(7)) == WhbtDenied);
    CHECK(val(FILE_WRITE_ACCESS, WHBT_OPEN_SIGNAL, whbt::request(6)) == WhbtWrongSession);
    CHECK(val(FILE_WRITE_ACCESS, WHBT_OPEN_SIGNAL, whbt::request(7, 0x40)) == WhbtBadHeader);
    CHECK(val(FILE_WRITE_ACCESS, WHBT_OPEN_SIGNAL, whbt::request(7, 0, 1)) == WhbtBadHeader);
    CHECK(val(FILE_WRITE_ACCESS, WHBT_OPEN_SIGNAL, whbt::request(7, 0, 0, {1})) == WhbtBadSize);
    CHECK(val(FILE_WRITE_ACCESS, WHBT_OPEN_SIGNAL, whbt::request(7), 1) == WhbtBadSize);

    CHECK(val(FILE_WRITE_ACCESS, WHBT_CLOSE_SIGNAL, whbt::request(7)) == WhbtOk);
    CHECK(val(FILE_WRITE_ACCESS, WHBT_OPEN_MEDIA, whbt::request(7)) == WhbtNotReady);
    CHECK(val(FILE_WRITE_ACCESS, WHBT_CLOSE_MEDIA, whbt::request(7, 0x51)) == WhbtWrongChannel);

    CHECK(val(FILE_READ_ACCESS, WHBT_WAIT_EVENT, whbt::request(7), sizeof(WHBT_STATUS)) == WhbtOk);
    CHECK(val(FILE_WRITE_ACCESS, WHBT_WAIT_EVENT, whbt::request(7), sizeof(WHBT_STATUS)) == WhbtDenied);
    CHECK(val(FILE_READ_ACCESS, WHBT_WAIT_EVENT, whbt::request(7), sizeof(WHBT_STATUS) - 1) == WhbtBadSize);
    CHECK(val(FILE_READ_ACCESS, WHBT_WAIT_EVENT, whbt::request(6), sizeof(WHBT_STATUS)) == WhbtWrongSession);
    CHECK(val(FILE_READ_ACCESS, WHBT_WAIT_EVENT, whbt::request(7, 0x40), sizeof(WHBT_STATUS)) == WhbtBadHeader);
    CHECK(val(FILE_READ_ACCESS, WHBT_WAIT_EVENT, whbt::request(7, 0, 1), sizeof(WHBT_STATUS)) == WhbtBadHeader);
    CHECK(val(FILE_READ_ACCESS, WHBT_WAIT_EVENT, whbt::request(7, 0, 0, {1}), sizeof(WHBT_STATUS)) == WhbtBadSize);

    b.signal_cid = 0x41;
    b.signal_mtu = 672;
    CHECK(val(FILE_WRITE_ACCESS, WHBT_OPEN_MEDIA, whbt::request(7)) == WhbtOk);
    b.media_cid = 0x51;
    b.media_mtu = 679;
    CHECK(val(FILE_WRITE_ACCESS, WHBT_CLOSE_MEDIA, whbt::request(7, 0x51)) == WhbtOk);
    CHECK(val(FILE_WRITE_ACCESS, WHBT_CLOSE_MEDIA, whbt::request(7, 0x41)) == WhbtWrongChannel);
    CHECK(val(FILE_WRITE_ACCESS, WHBT_CLOSE_MEDIA, whbt::request(7, 0x51, 1)) == WhbtBadHeader);
    CHECK(val(FILE_WRITE_ACCESS, WHBT_CLOSE_MEDIA, whbt::request(7, 0x51), 1) == WhbtBadSize);
}

void outbound_channels_and_ring() {
    WHBT_BTH_STATE st{};
    CHECK(WhbtBthOpen(&st, owner, rw) == WhbtNotReady);
    CHECK(WhbtBthBeginOpenOut(&st, FALSE) == WhbtNotReady);
    CHECK(WhbtBthPowerUp(&st) == WhbtOk);
    CHECK(WhbtBthOpen(&st, owner, rw) == WhbtOk);
    CHECK(!st.status_dirty);

    // Media cannot open before signaling.
    CHECK(WhbtBthBeginOpenOut(&st, TRUE) == WhbtNotReady);
    CHECK(WhbtBthBeginOpenOut(&st, FALSE) == WhbtOk);
    CHECK(WhbtBthBeginOpenOut(&st, FALSE) == WhbtBusy);

    // Undersized MTU rejected.
    CHECK(WhbtBthCompleteOpen(&st, FALSE, TRUE, 0x1001, 47) == WhbtFailed);
    CHECK(st.signal.phase == WhbtChanClosed && st.status_dirty);

    // Valid signaling open clamps MTU to WHBT_MAX_SIGNAL and sets dirty flag.
    CHECK(WhbtBthBeginOpenOut(&st, FALSE) == WhbtOk);
    CHECK(WhbtBthCompleteOpen(&st, FALSE, TRUE, 0x1002, 2000) == WhbtOk);
    CHECK(st.signal.phase == WhbtChanOpen && st.signal.tx_mtu == WHBT_MAX_SIGNAL);
    CHECK(st.device.binding.signal_cid >= 0x40 && st.device.binding.signal_mtu == WHBT_MAX_SIGNAL);
    CHECK(st.status_dirty);
    WHBT_STATUS snap{};
    check_status_decodes(st, true, snap);
    CHECK(!st.status_dirty && snap.signal_cid == st.signal.cid && !snap.media_cid);

    // Incoming signaling ring FIFO, undersized read preservation, and 16-slot cap.
    const UINT8 sdu1[] = {0x10, 0x01};
    const UINT8 sdu2[] = {0x20, 0x02, 0x03, 0x04};
    CHECK(WhbtBthPushSignal(&st, sdu1, 1) == WhbtBadPacket);
    CHECK(WhbtBthPushSignal(&st, sdu1, sizeof(sdu1)) == WhbtOk);
    CHECK(WhbtBthPushSignal(&st, sdu2, sizeof(sdu2)) == WhbtOk);
    UINT8 out[16]{};
    size_t got = 0;
    CHECK(WhbtBthPopSignal(&st, out, 1, &got) == WhbtBadSize && !got && st.ring_count == 2);
    CHECK(WhbtBthPopSignal(&st, out, sizeof(out), &got) == WhbtOk && got == 2);
    CHECK(std::memcmp(out, sdu1, 2) == 0);
    CHECK(WhbtBthPopSignal(&st, out, sizeof(out), &got) == WhbtOk && got == 4);
    CHECK(std::memcmp(out, sdu2, 4) == 0);
    CHECK(WhbtBthPopSignal(&st, out, sizeof(out), &got) == WhbtEmpty);
    for (UINT32 i = 0; i < WHBT_SIGNAL_RING_CAP; ++i) {
        UINT8 pkt[2] = {static_cast<UINT8>(i), 0x01};
        CHECK(WhbtBthPushSignal(&st, pkt, 2) == WhbtOk);
    }
    CHECK(WhbtBthPushSignal(&st, sdu1, 2) == WhbtBusy && st.ring_dropped == 1);

    // Media open, single in-flight token monotonicity, and close.
    CHECK(WhbtBthBeginMedia(&st, 1) == WhbtNotReady);
    CHECK(WhbtBthBeginOpenOut(&st, TRUE) == WhbtOk);
    CHECK(WhbtBthCompleteOpen(&st, TRUE, TRUE, 0x2001, 679) == WhbtOk);
    CHECK(st.device.binding.media_cid >= 0x40 &&
          st.device.binding.media_cid != st.device.binding.signal_cid);
    CHECK(st.device.binding.media_mtu == 679 && st.device.binding.streaming == 1);
    check_status_decodes(st, true, snap);
    CHECK(snap.media_cid == st.media.cid && snap.media_mtu == 679 && !snap.pending_token);

    CHECK(WhbtBthBeginMedia(&st, 1) == WhbtOk);
    CHECK(WhbtBthBeginMedia(&st, 2) == WhbtBusy);
    check_status_decodes(st, false, snap);
    CHECK(snap.pending_token == 1);
    CHECK(!WhbtBthFinishMedia(&st, 2));
    CHECK(WhbtBthFinishMedia(&st, 1));
    CHECK(WhbtBthBeginMedia(&st, 1) == WhbtStale);
    CHECK(WhbtBthBeginMedia(&st, 2) == WhbtOk);

    // Remote disconnect of signaling cascades media handle and clears ring/media state.
    UINT64 cascade = 0;
    CHECK(!WhbtBthChannelClosed(&st, FALSE, 0x9999, &cascade)); // Stale handle ignored.
    CHECK(WhbtBthChannelClosed(&st, FALSE, 0x1002, &cascade));
    CHECK(cascade == 0x2001 && !st.ring_count && !st.media_in_flight);
    CHECK(!st.device.binding.signal_cid && !st.device.binding.media_cid && !st.device.binding.streaming);
    CHECK(st.status_dirty);
}

void inbound_headset_connect_and_removal() {
    WHBT_BTH_STATE st{};
    CHECK(WhbtBthPowerUp(&st) == WhbtOk);

    // Headset connects signaling BEFORE service opens device handle!
    BOOLEAN isMedia = TRUE;
    CHECK(WhbtBthBeginOpenIn(&st, &isMedia) == WhbtOk && !isMedia);
    CHECK(WhbtBthCompleteOpen(&st, FALSE, TRUE, 0x3001, 672) == WhbtOk);

    // Service opens device -> immediately sees open signaling channel & dirty flag.
    CHECK(WhbtBthOpen(&st, owner, rw) == WhbtOk);
    CHECK(st.status_dirty && st.device.binding.signal_cid >= 0x40 && st.device.binding.signal_mtu == 672);

    // Headset opens second channel -> automatically claimed as media.
    CHECK(WhbtBthBeginOpenIn(&st, &isMedia) == WhbtOk && isMedia);
    CHECK(WhbtBthCompleteOpen(&st, TRUE, TRUE, 0x3002, 1500) == WhbtOk);
    CHECK(st.media.tx_mtu == WHBT_MAX_MEDIA && st.device.binding.streaming == 1);

    // 3rd incoming connection rejected while both channels open.
    CHECK(WhbtBthBeginOpenIn(&st, &isMedia) == WhbtBusy);

    // Cleanup clears owner binding and resets tokens; reopen gets new generation.
    WhbtBthCleanup(&st, owner);
    CHECK(WhbtBthOpen(&st, other, rw) == WhbtOk);
    CHECK(st.device.binding.session == 2 && st.device.binding.media_cid == st.media.cid);

    // Surprise removal permanently locks the instance.
    WhbtBthPowerDown(&st, TRUE);
    CHECK(st.signal.phase == WhbtChanClosed && st.media.phase == WhbtChanClosed);
    CHECK(WhbtBthPowerUp(&st) == WhbtNotReady);
    CHECK(WhbtBthOpen(&st, owner, rw) == WhbtNotReady);
    CHECK(WhbtBthBeginOpenIn(&st, &isMedia) == WhbtNotReady);

    // Reopen CID collision test across 32 cycles.
    WHBT_BTH_STATE cyc{};
    CHECK(WhbtBthPowerUp(&cyc) == WhbtOk && WhbtBthOpen(&cyc, owner, rw) == WhbtOk);
    for (int i = 0; i < 32; ++i) {
        CHECK(WhbtBthBeginOpenOut(&cyc, FALSE) == WhbtOk);
        CHECK(WhbtBthCompleteOpen(&cyc, FALSE, TRUE, 0x4000 + i, 672) == WhbtOk);
        CHECK(WhbtBthBeginOpenOut(&cyc, TRUE) == WhbtOk);
        CHECK(WhbtBthCompleteOpen(&cyc, TRUE, TRUE, 0x5000 + i, 679) == WhbtOk);
        CHECK(cyc.signal.cid >= 0x40 && cyc.media.cid >= 0x40 && cyc.signal.cid != cyc.media.cid);
        UINT64 h = 0;
        CHECK(WhbtBthBeginClose(&cyc, TRUE, &h) && h == static_cast<UINT64>(0x5000 + i));
        CHECK(WhbtBthBeginClose(&cyc, FALSE, &h) && h == static_cast<UINT64>(0x4000 + i));
    }
}
} // namespace

int main() {
    abi_channel_control_validation();
    outbound_channels_and_ring();
    inbound_headset_connect_and_removal();
    std::printf("%d checks, BthPort channel state machine passed\n", checks);
    return 0;
}

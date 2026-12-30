#include "driver_lifecycle.h"
#include "offline_driver.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
int checks = 0;
void check(bool ok, const char* expression, int line) {
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expression);
        std::exit(1);
    }
}
#define CHECK(expr) check((expr), #expr, __LINE__)

constexpr UINT64 owner = 11, other = 12;
constexpr UINT32 rw = FILE_READ_ACCESS | FILE_WRITE_ACCESS;
constexpr size_t n = sizeof(WHBT_STATUS);

void reject(const WHBT_DEVICE& d, WHBT_RESULT expected, UINT64 file = owner,
            UINT32 code = WHBT_QUERY,
            whbt::Buffer bytes = whbt::request(), size_t output = n) {
    const auto before = bytes;
    size_t returned = SIZE_MAX;
    CHECK(WhbtDispatch(&d, file, code, bytes.data(), bytes.size(),
                       output, &returned) == expected);
    CHECK(!returned && bytes == before);
}

UINT64 query(const WHBT_DEVICE& d, UINT64 file) {
    auto bytes = whbt::request();
    bytes.resize(n + 1, 0xa5);
    size_t returned = 0;
    CHECK(WhbtDispatch(&d, file, WHBT_QUERY, bytes.data(),
                       sizeof(WHBT_REQUEST), bytes.size(), &returned) == WhbtOk);
    CHECK(returned == n && bytes[n] == 0xa5);
    WHBT_STATUS status{};
    CHECK(whbt::decode_status(bytes, returned, status));
    CHECK(status.session && !status.signal_cid && !status.signal_mtu &&
          !status.media_cid && !status.media_mtu && !status.pending_token);
    for (auto offset : {offsetof(WHBT_STATUS, signal_mtu), offsetof(WHBT_STATUS, media_cid),
                        offsetof(WHBT_STATUS, media_mtu), offsetof(WHBT_STATUS, pending_token)}) {
        bytes[offset] = 1;
        CHECK(!whbt::decode_status(bytes, returned, status));
        bytes[offset] = 0;
    }
    return status.session;
}
}

int main() {
    WHBT_DEVICE d{};
    CHECK(WhbtOpen(&d, owner, rw) == WhbtNotReady);
    reject(d, WhbtNotReady);
    CHECK(WhbtPowerUp(&d) == WhbtOk);
    CHECK(WhbtOpen(&d, 0, rw) == WhbtDenied);
    CHECK(WhbtOpen(&d, owner, FILE_READ_ATTRIBUTES) == WhbtDenied);
    CHECK(WhbtOpen(&d, owner, rw) == WhbtOk);
    CHECK(WhbtOpen(&d, other, rw) == WhbtBusy);
    reject(d, WhbtDenied, other);
    WhbtCleanup(&d, owner);
    CHECK(!d.owner_access);
    CHECK(WhbtOpen(&d, owner, FILE_WRITE_DATA) == WhbtOk);
    reject(d, WhbtDenied);
    WhbtCleanup(&d, owner);
    CHECK(WhbtOpen(&d, owner, FILE_READ_DATA) == WhbtOk);
    reject(d, WhbtDenied, owner, WHBT_CANCEL, whbt::request(d.binding.session, 0x41, 1), 0);
    WhbtCleanup(&d, owner);
    CHECK(WhbtOpen(&d, owner, rw) == WhbtOk);
    reject(d, WhbtUnknownCode, owner, WHBT_QUERY ^ 1);
    reject(d, WhbtBadSize, owner, WHBT_QUERY, whbt::request(), n - 1);
    auto bad = whbt::request();
    bad[0]++;
    reject(d, WhbtBadVersion, owner, WHBT_QUERY, bad);
    bad.pop_back();
    reject(d, WhbtBadSize, owner, WHBT_QUERY, bad);

    WhbtCleanup(&d, other);
    const auto first = query(d, owner);
    for (const auto code : {WHBT_LAB_WAIT, WHBT_LAB_COMPLETE, WHBT_LAB_CANCEL}) {
        auto validate = [&](UINT32 access, whbt::Buffer bytes, size_t output = 0) {
            WHBT_REQUEST h{};
            return WhbtValidate(&d.binding, owner, access, code, bytes.data(), bytes.size(), output, &h);
        };
        const auto valid = whbt::request(first, 0, 1);
        CHECK(validate(rw, valid) == WhbtOk);
        CHECK(validate(FILE_READ_DATA, valid) == WhbtDenied);
        CHECK(validate(FILE_WRITE_DATA, valid) == WhbtDenied);
        CHECK(validate(rw, whbt::request(first - 1, 0, 1)) == WhbtWrongSession);
        CHECK(validate(rw, whbt::request(first)) == WhbtBadHeader);
        CHECK(validate(rw, whbt::request(first, 0x40, 1)) == WhbtBadHeader);
        CHECK(validate(rw, whbt::request(first, 0, 1, {1})) == WhbtBadSize);
        CHECK(validate(rw, valid, 1) == WhbtBadSize);
        CHECK(validate(rw, valid, 13) == WhbtBadSize);
        CHECK(validate(rw, valid, 14) == (code == WHBT_LAB_COMPLETE ? WhbtOk : WhbtBadSize));
        CHECK(validate(rw, valid, WHBT_MAX_MEDIA) == (code == WHBT_LAB_COMPLETE ? WhbtOk : WhbtBadSize));
        CHECK(validate(rw, valid, WHBT_MAX_MEDIA + 1) == WhbtBadSize);
        d.binding.signal_cid = 0x40;
        CHECK(validate(rw, valid) == WhbtNotReady);
        d.binding.signal_cid = 0;
    }
    {
        auto rtp = [](size_t size) {
            whbt::Buffer data(size, 0);
            if (size > 0) data[0] = 0x80;
            if (size > 1) data[1] = 96;
            if (size > 12) data[12] = 1;
            if (size > 13) data[13] = 0xaa;
            return data;
        };
        auto validate = [&](UINT32 access, const whbt::Buffer& bytes, size_t output = 0) {
            WHBT_REQUEST h{};
            return WhbtValidate(&d.binding, owner, access, WHBT_LAB_TRANSFER,
                                bytes.data(), bytes.size(), output, &h);
        };
        for (size_t payloadSize : {size_t(14), size_t(233), size_t(679), size_t(WHBT_MAX_MEDIA)}) {
            const auto valid = whbt::request(first, 0, 1, rtp(payloadSize));
            WHBT_REQUEST h{};
            CHECK(WhbtValidate(&d.binding, owner, rw, WHBT_LAB_TRANSFER,
                               valid.data(), valid.size(), 0, &h) == WhbtOk);
            CHECK(h.session == first && h.token == 1 && !h.remote_cid &&
                  h.offset == sizeof(WHBT_REQUEST) && h.length == payloadSize &&
                  h.size == sizeof(WHBT_REQUEST) + payloadSize);
        }
        const auto packet = whbt::request(first, 0, 1, rtp(233));
        CHECK(validate(FILE_READ_DATA, packet) == WhbtDenied);
        CHECK(validate(FILE_WRITE_DATA, packet) == WhbtDenied);
        CHECK(validate(rw, whbt::request(first - 1, 0, 1, rtp(233))) == WhbtWrongSession);
        CHECK(validate(rw, whbt::request(first, 0, 0, rtp(233))) == WhbtBadHeader);
        CHECK(validate(rw, whbt::request(first, 0x41, 1, rtp(233))) == WhbtBadHeader);
        CHECK(validate(rw, whbt::request(first, 0, 1)) == WhbtBadSize);
        CHECK(validate(rw, packet, 1) == WhbtBadSize);
        CHECK(validate(rw, packet, 233) == WhbtBadSize);
        CHECK(validate(rw, whbt::request(first, 0, 1, rtp(13))) == WhbtBadPacket);
        for (size_t offset : {size_t(32), size_t(33), size_t(44)}) {
            auto corrupt = packet;
            corrupt[offset] ^= 0xff;
            CHECK(validate(rw, corrupt) == WhbtBadPacket);
        }
        whbt::Buffer unaligned(1, 0);
        unaligned.insert(unaligned.end(), packet.begin(), packet.end());
        WHBT_REQUEST h{};
        CHECK(WhbtValidate(&d.binding, owner, rw, WHBT_LAB_TRANSFER,
                           unaligned.data() + 1, packet.size(), 0, &h) == WhbtOk);
        CHECK(h.token == 1 && h.length == 233);
        d.binding.media_cid = 0x41;
        CHECK(validate(rw, packet) == WhbtNotReady);
        d.binding.media_cid = 0;
        d.binding.streaming = 1;
        CHECK(validate(rw, packet) == WhbtNotReady);
        d.binding.streaming = 0;
    }
    reject(d, WhbtNotReady, owner, WHBT_READ_SIGNAL, whbt::request(first, 0x40));
    reject(d, WhbtNotReady, owner, WHBT_SEND_SIGNAL, whbt::request(first, 0x40, 0, {1, 2}), 0);
    reject(d, WhbtNotReady, owner, WHBT_SEND_MEDIA, whbt::request(first, 0x41, 1, {1}), 0);
    reject(d, WhbtNotReady, owner, WHBT_CANCEL, whbt::request(first, 0x41, 1), 0);
    WhbtCleanup(&d, owner);
    WhbtCleanup(&d, owner);
    reject(d, WhbtDenied);
    CHECK(WhbtOpen(&d, owner, rw) == WhbtOk);
    const auto second = query(d, owner);
    CHECK(second != first);
    reject(d, WhbtWrongSession, owner, WHBT_CANCEL, whbt::request(first, 0x41, 1), 0);

    WhbtPowerDown(&d, FALSE);
    CHECK(!d.owner_access);
    reject(d, WhbtNotReady);
    CHECK(WhbtPowerUp(&d) == WhbtOk);
    reject(d, WhbtDenied);
    CHECK(WhbtOpen(&d, other, rw) == WhbtOk);
    WhbtCleanup(&d, owner);
    CHECK(query(d, other) != second);
    WhbtPowerDown(&d, TRUE);
    WhbtCleanup(&d, other);
    WhbtPowerDown(&d, FALSE);
    CHECK(!d.owner_access);
    CHECK(WhbtPowerUp(&d) == WhbtNotReady);
    CHECK(WhbtOpen(&d, other, rw) == WhbtNotReady);
    reject(d, WhbtNotReady, other);

    WHBT_DEVICE exhausted{};
    exhausted.generation = MAXUINT64;
    CHECK(WhbtPowerUp(&exhausted) == WhbtOk);
    CHECK(WhbtOpen(&exhausted, owner, rw) == WhbtFailed);
    CHECK(!exhausted.binding.session && !exhausted.binding.owner_file);
    std::printf("%d checks, offline KMDF lifecycle passed\n", checks);
}

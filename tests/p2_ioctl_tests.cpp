#include "offline_driver.h"
#include "l2cap_link.h"

extern "C" {
#include "sim_sink.h"
}

#include <cstdio>
#include <cstring>

namespace {

using whbt::Buffer;
using whbt::OfflineDriver;
using whbt::request;
constexpr a2dp::Channel sig{AVDTP_PSM, 0x40, 0x50, 672};
constexpr a2dp::Channel media{AVDTP_PSM, 0x41, 0x51, 679};
constexpr UINT64 owner = 7, epoch = 0x100000003ULL;
constexpr WHBT_BINDING binding{owner, epoch, sig.remote, sig.tx_mtu, media.remote, media.tx_mtu, 0};
constexpr UINT32 read_access = FILE_READ_ACCESS, write_access = FILE_WRITE_ACCESS;
int checks = 0, failures = 0;

void check(bool ok, const char* expression, int line) {
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expression);
        ++failures;
    }
}
#define CHECK(expr) check((expr), #expr, __LINE__)

WHBT_RESULT send(OfflineDriver& d, UINT32 code, Buffer bytes) {
    const auto reply = d.ioctl(owner, write_access, code, bytes, bytes.size(), 0);
    CHECK(!reply.bytes);
    return reply.result;
}

WHBT_STATUS query(OfflineDriver& d) {
    auto bytes = request();
    WHBT_STATUS status{};
    const auto reply = d.ioctl(owner, read_access, WHBT_QUERY, bytes, bytes.size(), sizeof(status));
    CHECK(reply.result == WhbtOk && reply.bytes == sizeof(status));
    CHECK(whbt::decode_status(bytes, reply.bytes, status));
    CHECK(status.version == WHBT_VERSION && status.size == sizeof(status) && !status.reserved);
    CHECK(status.session == epoch && status.signal_cid == sig.remote && status.media_cid == media.remote);
    return status;
}

Buffer rtp(size_t size = 233) {
    Buffer data(size, 0);
    data[0] = 0x80;
    data[1] = 96;
    data[12] = 1;
    data[13] = 0xaa;
    return data;
}

void validation() {
    OfflineDriver d(binding);
    auto bytes = request();
    const auto n = bytes.size();
    CHECK(d.ioctl(0, read_access, WHBT_QUERY, bytes, n, n).result == WhbtDenied);
    CHECK(d.ioctl(owner + 1, read_access, WHBT_QUERY, bytes, n, n).result == WhbtDenied);
    CHECK(d.ioctl(owner, write_access, WHBT_QUERY, bytes, n, n).result == WhbtDenied);
    CHECK(d.ioctl(owner, read_access, WHBT_QUERY, bytes, n, n - 1).result == WhbtBadSize);
    CHECK(d.ioctl(owner, read_access, WHBT_QUERY, bytes, n, n + 1).result == WhbtBadSize);
    CHECK(d.ioctl(owner, read_access, WHBT_QUERY, bytes, SIZE_MAX, 0).result == WhbtBadSize);
    CHECK(bytes == request());
    WHBT_STATUS decoded{};
    auto status = query(d);
    std::memcpy(bytes.data(), &status, sizeof(status));
    CHECK(!whbt::decode_status(bytes, n - 1, decoded));
    status.media_cid = status.signal_cid;
    std::memcpy(bytes.data(), &status, sizeof(status));
    CHECK(!whbt::decode_status(bytes, n, decoded) && !decoded.session);
    bytes = request();
    for (auto bit : {1u, 2u, 0x4000u, 0x10000u, 0x80000000u}) {
        CHECK(d.ioctl(owner, 3, WHBT_QUERY ^ bit, bytes, n, n).result == WhbtUnknownCode);
    }
    for (size_t i = 0; i < n; ++i)
        CHECK(d.ioctl(owner, read_access, WHBT_QUERY, bytes, i, n).result == WhbtBadSize);

    auto packet = request(epoch, media.remote, 1, rtp());
    CHECK(send(d, WHBT_SEND_MEDIA, packet) == WhbtNotReady);
    d.set_streaming(true);
    CHECK(d.ioctl(owner, read_access, WHBT_SEND_MEDIA, packet, packet.size(), 0).result == WhbtDenied);
    CHECK(d.ioctl(owner, write_access, WHBT_SEND_MEDIA, packet, packet.size(), 1).result == WhbtBadSize);
    CHECK(send(d, WHBT_SEND_MEDIA, request(epoch - 1, media.remote, 1, rtp())) == WhbtWrongSession);
    CHECK(send(d, WHBT_SEND_MEDIA, request(epoch, sig.remote, 1, rtp())) == WhbtWrongChannel);
    CHECK(send(d, WHBT_SEND_MEDIA, request(epoch, media.remote, 0, rtp())) == WhbtBadHeader);
    CHECK(send(d, WHBT_SEND_MEDIA, request(epoch, media.remote, 1, rtp(680))) == WhbtBadSize);
    CHECK(send(d, WHBT_SEND_SIGNAL, request(epoch, sig.remote, 0, Buffer(673))) == WhbtBadSize);
    CHECK(request(epoch, media.remote, 1, Buffer(1025)).empty());
    CHECK(send(d, WHBT_CANCEL, packet) == WhbtBadSize);
    CHECK(send(d, WHBT_SEND_SIGNAL, request(epoch, sig.remote, 0, {0})) == WhbtBadPacket);

    WHBT_REQUEST h{};
    CHECK(WhbtValidate(&binding, owner, write_access, WHBT_SEND_MEDIA, nullptr, n, 0, &h) == WhbtBadSize);
    for (size_t offset : {0u, 2u, 4u, 24u, 27u, 28u, 29u, 32u, 33u, 44u}) {
        auto corrupt = packet;
        corrupt[offset] ^= 0xff;
        CHECK(send(d, WHBT_SEND_MEDIA, corrupt) != WhbtPending);
    }
    Buffer unaligned(1, 0);
    unaligned.insert(unaligned.end(), packet.begin(), packet.end());
    auto streaming = binding;
    streaming.streaming = 1;
    CHECK(WhbtValidate(&streaming, owner, write_access, WHBT_SEND_MEDIA, unaligned.data() + 1,
                       packet.size(), 0, &h) == WhbtOk);
    CHECK(h.token == 1 && h.offset == sizeof(h) && h.length == 233);
    CHECK(!query(d).pending_token && d.pending_data().empty());
}

void buffered_signal() {
    OfflineDriver d(binding);
    const Buffer signal{0, AVDTP_DISCOVER};
    CHECK(d.receive_signal(signal.data(), signal.size()));
    auto buffer = request(epoch, sig.remote);
    auto read = [&](size_t output) {
        return d.ioctl(owner, read_access, WHBT_READ_SIGNAL, buffer, sizeof(WHBT_REQUEST), output);
    };
    CHECK(read(1).result == WhbtBadSize);
    CHECK(buffer == request(epoch, sig.remote));
    const auto reply = read(2);
    CHECK(reply.result == WhbtOk && reply.bytes == 2);
    CHECK(std::memcmp(buffer.data(), signal.data(), 2) == 0);
    buffer = request(epoch, sig.remote);
    CHECK(read(2).result == WhbtEmpty);
    for (int i = 0; i < 16; ++i) CHECK(d.receive_signal(signal.data(), signal.size()));
    CHECK(!d.receive_signal(signal.data(), signal.size()));
    CHECK(!d.receive_signal(nullptr, 2));
}

void completion_order() {
    OfflineDriver d(binding);
    d.set_streaming(true);
    constexpr UINT64 token = 0x100000005ULL;
    auto packet = request(epoch, media.remote, token, rtp(679));
    CHECK(d.ioctl(owner, write_access, WHBT_SEND_MEDIA, packet, packet.size(), 0).result == WhbtPending);
    packet.clear();
    CHECK(d.pending_data() == rtp(679) && query(d).pending_token == token);
    CHECK(send(d, WHBT_SEND_MEDIA, request(epoch, media.remote, token + 1, rtp())) == WhbtBusy);
    CHECK(!d.post(epoch - 1, token, true) && !d.post(epoch, token - 1, true));
    UINT64 done = 0;
    CHECK(d.poll(done) == WhbtEmpty && !done);
    CHECK(send(d, WHBT_CANCEL, request(epoch, media.remote, token + 1)) == WhbtStale);
    CHECK(send(d, WHBT_CANCEL, request(epoch, media.remote, token)) == WhbtOk);
    CHECK(send(d, WHBT_CANCEL, request(epoch, media.remote, token)) == WhbtStale);
    CHECK(d.pending_data().size() == 679);
    CHECK(d.post(epoch, token, true) && !d.post(epoch, token, true));
    CHECK(d.poll(done) == WhbtCancelled && done == token);
    CHECK(d.pending_data().empty() && d.poll(done) == WhbtEmpty && !done);
    CHECK(send(d, WHBT_SEND_MEDIA, request(epoch, media.remote, token, rtp())) == WhbtStale);
    CHECK(send(d, WHBT_SEND_MEDIA, request(epoch, media.remote, token + 1, rtp())) == WhbtPending);
    CHECK(d.post(epoch, token + 1, false));
    CHECK(send(d, WHBT_CANCEL, request(epoch, media.remote, token + 1)) == WhbtStale);
    CHECK(d.poll(done) == WhbtFailed && done == token + 1);
    CHECK(send(d, WHBT_SEND_MEDIA, request(epoch, media.remote, token + 2, rtp())) == WhbtPending);
    d.shutdown();
    CHECK(send(d, WHBT_CANCEL, request(epoch, media.remote, token + 2)) == WhbtDenied);
    CHECK(d.post(epoch, token + 2, true) && d.poll(done) == WhbtCancelled && done == token + 2);
    const UINT8 discover[] = {0, AVDTP_DISCOVER};
    CHECK(!d.receive_signal(discover, sizeof(discover)));
}

// Exercise both sides of the ABI. Only the simulated peer controls the channel
// state. The service receives no callback until it polls the completion port.
struct Lab {
    OfflineDriver driver{binding};
    WHBT_STATUS status = query(driver);
    a2dp::L2capLink::Time now{};
    a2dp::L2capLink link{false, [this] { return now; }};
    sim_sink sink{};

    explicit Lab(bool fallback) {
        sim_sink_init(&sink, [](void* context, const uint8_t* data, size_t size) {
            const bool ok = static_cast<Lab*>(context)->driver.receive_signal(data, size);
            CHECK(ok);
            return ok ? 0 : -1;
        }, this);
        sink.reject_ldac = fallback;
        CHECK(link.connect(sig, true));
        pump();
        CHECK(link.session().state() == AVDTP_SRC_WAIT_MEDIA);
        CHECK(link.attach_media(link.media_request(), media, true));
        pump();
        CHECK(sink.streaming && link.session().state() == AVDTP_SRC_STREAMING);
    }

    void pump() {
        for (int i = 0; i < 64; ++i) {
            auto rx = request(status.session, status.signal_cid);
            rx.resize(WHBT_MAX_SIGNAL);
            const auto reply = driver.ioctl(owner, read_access, WHBT_READ_SIGNAL, rx,
                                            sizeof(WHBT_REQUEST), rx.size());
            if (reply.result == WhbtOk) {
                CHECK(link.receive(sig.local, rx.data(), reply.bytes));
                continue;
            }
            CHECK(reply.result == WhbtEmpty);
            a2dp::Sdu tx{};
            if (!link.take(tx)) return;
            CHECK(!tx.token);
            auto message = request(status.session, tx.destination, 0, tx.bytes);
            CHECK(send(driver, WHBT_SEND_SIGNAL, message) == WhbtOk);
            Buffer data;
            CHECK(driver.take_signal(data) && data == tx.bytes);
            sim_sink_on_signal(&sink, data.data(), data.size());
            driver.set_streaming(sink.streaming != 0);
        }
        CHECK(false);
    }

    UINT64 submit() {
        a2dp::Sdu tx{};
        CHECK(link.take(tx) && tx.token && tx.destination == status.media_cid);
        CHECK(send(driver, WHBT_SEND_MEDIA,
                   request(status.session, tx.destination, tx.token, tx.bytes)) == WhbtPending);
        CHECK(driver.pending_data() == tx.bytes);
        return tx.token;
    }
};

void streaming(bool fallback) {
    Lab lab(fallback);
    const int16_t pcm[960 * 2]{};
    auto& link = lab.link;
    auto& driver = lab.driver;
    CHECK(link.write(pcm, 960, 48000));
    CHECK(link.close()); // Drain before Close, including the encoder tail.
    size_t count = 0;
    while (link.session().state() == AVDTP_SRC_STREAMING && count < 32) {
        const auto id = lab.submit();
        const auto& bytes = driver.pending_data();
        CHECK(bytes.size() > 13 && bytes[13] == (fallback ? 0x9c : 0xaa));
        CHECK(driver.post(epoch, id, true));
        CHECK(link.session().tx_stats().completed == count);
        UINT64 done = 0;
        CHECK(driver.poll(done) == WhbtOk && done == id);
        CHECK(link.complete(done, true));
        ++count;
    }
    CHECK(count > 1 && link.session().tx_stats().completed == count);
    lab.pump();
    CHECK(link.session().state() == AVDTP_SRC_IDLE && !lab.sink.streaming);
}

void timeout_and_failure() {
    for (bool timeout : {false, true}) {
        Lab lab(false);
        const int16_t pcm[960 * 2]{};
        CHECK(lab.link.write(pcm, 960, 48000));
        const auto id = lab.submit();
        if (timeout) {
            lab.now += a2dp::L2capLink::media_timeout;
            lab.link.dispatch();
            CHECK(send(lab.driver, WHBT_CANCEL, request(epoch, media.remote, id)) == WhbtOk);
        }
        CHECK(lab.driver.post(epoch, id, timeout));
        UINT64 done = 0;
        CHECK(lab.driver.poll(done) == (timeout ? WhbtCancelled : WhbtFailed));
        CHECK(done == id && !lab.link.complete(done, false));
        const auto& stats = lab.link.session().tx_stats();
        CHECK(stats.completed == 0 && stats.cancelled == (timeout ? 1u : 0u));
        CHECK(stats.failed == (timeout ? 0u : 1u) && lab.link.session().queue_depth() == 0);
        CHECK(lab.link.session().state() == AVDTP_SRC_ABORTING);
        lab.pump();
        CHECK(lab.link.session().state() == AVDTP_SRC_IDLE);
    }
}

} // namespace

int main() {
    validation();
    buffered_signal();
    completion_order();
    streaming(false);
    streaming(true);
    timeout_and_failure();
    std::printf("p2_ioctl_tests: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}

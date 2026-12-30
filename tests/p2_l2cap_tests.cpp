#include "l2cap_timer_win.h"

extern "C" {
#include "sim_sink.h"
}

#include <cstdio>

namespace {

using namespace std::chrono_literals;
using a2dp::L2capLink;
using a2dp::Sdu;
using a2dp::Wake;
constexpr a2dp::Channel signal{AVDTP_PSM, 0x40, 0x51, 672};
constexpr a2dp::Channel media{AVDTP_PSM, 0x41, 0x52, 679};
constexpr auto idle = (L2capLink::Time::max)();
const int16_t pcm[960 * 2]{};
int checks = 0;
int failures = 0;

void check(bool ok, const char* expression, int line) {
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expression);
        ++failures;
    }
}
#define CHECK(expr) check((expr), #expr, __LINE__)

struct Peer {
    sim_sink sink{};
    std::deque<std::vector<uint8_t>> replies;
    L2capLink& link;

    explicit Peer(L2capLink& owner) : link(owner) {
        sim_sink_init(&sink, [](void* ctx, const uint8_t* data, size_t size) {
            static_cast<Peer*>(ctx)->replies.emplace_back(data, data + size);
            return 0;
        }, this);
    }

    void pump() {
        Sdu p{};
        for (int i = 0; i < 64; ++i) {
            if (!replies.empty()) {
                const auto& data = replies.front();
                CHECK(link.receive(signal.local, data.data(), data.size()));
                replies.pop_front();
            } else if (link.take(p)) {
                CHECK(!p.token && p.destination == signal.remote && p.bytes.size() <= signal.tx_mtu);
                if (p.token) return;
                sim_sink_on_signal(&sink, p.bytes.data(), p.bytes.size());
            } else {
                return;
            }
        }
        CHECK(false);
    }

    void negotiate(bool initiate = true) {
        CHECK(link.connect(signal, initiate));
        if (!initiate) {
            sink.initiate = 1;
            sim_sink_connect(&sink);
        }
        pump();
        CHECK(link.media_request() && link.initiate_media() == initiate);
        CHECK(link.session().state() == AVDTP_SRC_WAIT_MEDIA);
    }

    void start(bool initiate = true) {
        CHECK(link.attach_media(link.media_request(), media, initiate));
        pump();
        CHECK(sink.streaming && link.session().state() == AVDTP_SRC_STREAMING);
    }
};

void channels_and_rtp() {
    L2capLink::Time now{};
    L2capLink link(true, [&] { return now; });
    Peer peer(link);
    const auto& session = link.session();
    CHECK(!link.connect({0x17, 0x40, 0x50, 672}, true));
    CHECK(!link.connect({AVDTP_PSM, 0x01, 0x50, 672}, true));
    CHECK(!link.connect({AVDTP_PSM, 0x40, 0x50, 47}, true));
    peer.negotiate();
    CHECK(!link.connect(signal, true));
    const auto request = link.media_request();
    CHECK(!link.attach_media(request + 1, media, true));
    CHECK(!link.attach_media(request, media, false));
    CHECK(!link.attach_media(request, signal, true));
    CHECK(!link.attach_media(request, {AVDTP_PSM, 0x41, signal.remote, 679}, true));
    peer.start();
    CHECK(!link.attach_media(request, media, true));
    const uint8_t abort[] = {0, AVDTP_ABORT, AVDTP_SRC_SEID_LDAC << 2};
    CHECK(!link.receive(media.local, abort, sizeof(abort)));
    CHECK(!link.receive(signal.local, abort, AVDTP_SIG_MTU_DEFAULT + 1));
    CHECK(link.next_deadline() == now + 20ms);
    now += 95ms;
    link.dispatch();
    CHECK(link.abr_ticks() == 1 && link.next_deadline() == now + 5ms);
    link.dispatch();
    CHECK(link.abr_ticks() == 1);
    CHECK(link.write(pcm, 960, 48000));
    CHECK(session.active_codec() == A2DP_SEL_NONE);
    Sdu p{};
    CHECK(link.take(p));
    CHECK(p.token && p.destination == media.remote && p.bytes.size() <= media.tx_mtu);
    CHECK(p.bytes.size() > 13 && p.bytes[13] == 0xaa);
    CHECK(!link.complete(p.token + 1, true));
    CHECK(link.complete(p.token, true));
    CHECK(!link.complete(p.token, true));
    CHECK(session.active_codec() == A2DP_SEL_LDAC);
    CHECK(link.suspend());
    peer.pump();
    CHECK(link.next_deadline() == idle);
    now += 1s;
    CHECK(link.resume());
    peer.pump();
    CHECK(link.next_deadline() == now + 20ms);
    CHECK(link.write(pcm, 960, 48000));
    CHECK(link.close());
    CHECK(link.next_deadline() == now + 250ms);
    for (int i = 0; i < 32 && session.state() == AVDTP_SRC_STREAMING; ++i) {
        CHECK(link.take(p) && p.destination == media.remote);
        CHECK(link.complete(p.token, true));
    }
    peer.pump();
    CHECK(session.state() == AVDTP_SRC_IDLE && link.next_deadline() == idle);
}

void expiry_and_reconnect() {
    L2capLink::Time now{};
    L2capLink link(false, [&] { return now; });
    Sdu p{};
    CHECK(link.connect(signal, true));
    CHECK(link.next_deadline() == now + 5s);
    now += 4s;
    const uint8_t discover[] = {0x10, AVDTP_DISCOVER};
    CHECK(link.receive(signal.local, discover, sizeof(discover)));
    CHECK(link.next_deadline() == now + 1s);
    now += 1s;
    link.dispatch();
    CHECK(link.session().state() == AVDTP_SRC_FAILED);
    CHECK(link.take(p) && (p.bytes.at(0) & 3) == AVDTP_MSG_ACCEPT);
    CHECK(!link.take(p) && link.next_deadline() == idle);
    link.disconnect();

    Peer peer(link);
    peer.negotiate(false);
    const auto old = link.media_request();
    now += 5s;
    CHECK(!link.attach_media(old, media, false));
    CHECK(link.session().state() == AVDTP_SRC_ABORTING);
    now += 5s;
    link.dispatch();
    CHECK(!link.take(p) && link.session().state() == AVDTP_SRC_IDLE);
    link.disconnect();

    Peer incoming(link);
    incoming.negotiate(false);
    CHECK(!link.attach_media(old, media, false));
    incoming.start(false);
    CHECK(link.next_deadline() == idle);
    CHECK(link.write(pcm, 960, 48000) && link.take(p));
    const auto stale = p.token;
    now += 249ms;
    link.dispatch();
    CHECK(link.session().state() == AVDTP_SRC_STREAMING);
    now += 1ms;
    CHECK(!link.complete(stale, true));
    CHECK(link.session().state() == AVDTP_SRC_ABORTING);
    CHECK(link.session().tx_stats().cancelled == 1 && !link.session().queue_depth());
    incoming.pump();
    link.disconnect();

    Peer fallback(link);
    fallback.sink.reject_ldac = 1;
    fallback.negotiate();
    fallback.start();
    CHECK(link.write(pcm, 960, 48000) && link.take(p));
    CHECK(p.bytes.size() > 13 && p.bytes[13] == 0x9c);
    CHECK(!link.complete(stale, true) && link.complete(p.token, true));
    CHECK(link.session().active_codec() == A2DP_SEL_SBC);
    link.disconnect();
    CHECK(!link.take(p) && link.next_deadline() == idle);
}

void rejected_mtu_and_lost_start() {
    L2capLink::Time now{};
    L2capLink link(false, [&] { return now; });
    Peer peer(link);
    peer.negotiate();
    auto undersized = media;
    undersized.tx_mtu = 678;
    CHECK(!link.attach_media(link.media_request(), undersized, true));
    CHECK(link.session().state() == AVDTP_SRC_ABORTING);
    peer.pump();
    CHECK(!peer.sink.streaming && !link.media_request());
    link.disconnect();
    Peer other(link);
    other.negotiate();
    CHECK(link.attach_media(link.media_request(), media, true));
    Sdu p{};
    CHECK(link.take(p) && p.bytes.at(1) == AVDTP_START);
    sim_sink_on_signal(&other.sink, p.bytes.data(), p.bytes.size());
    now += 5s;
    other.pump(); // The late Start response cannot beat the existing deadline.
    CHECK(link.session().state() == AVDTP_SRC_IDLE && !other.sink.streaming);
    CHECK(!link.write(pcm, 960, 48000));
}

void peer_cancels_queued_start() {
    L2capLink link;
    Peer peer(link);
    peer.negotiate();
    CHECK(link.attach_media(link.media_request(), media, true));
    const uint8_t abort[] = {0x20, AVDTP_ABORT, AVDTP_SRC_SEID_LDAC << 2};
    CHECK(link.receive(signal.local, abort, sizeof(abort)));
    CHECK(link.session().state() == AVDTP_SRC_IDLE && link.next_deadline() == idle);
    Sdu reply{};
    CHECK(link.take(reply) && reply.bytes.size() == 2 && reply.bytes[1] == AVDTP_ABORT);
    CHECK(!link.take(reply));
}

void windows_timer() {
    L2capLink link(true);
    a2dp::LinkTimer timer;
    HANDLE wake = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    CHECK(wake != nullptr);
    if (!wake) return;
    CHECK(timer.wait(link, wake) == Wake::Idle);
    Peer peer(link);
    peer.negotiate();
    peer.start();
    CHECK(SetEvent(wake));
    CHECK(timer.wait(link, wake) == Wake::Interrupted);
    CHECK(ResetEvent(wake));
    const auto before = link.abr_ticks();
    const auto due = link.next_deadline();
    CHECK(timer.wait(link, wake) == Wake::Timer);
    CHECK(L2capLink::Clock::now() >= due && link.abr_ticks() == before + 1);
    link.disconnect();
    CHECK(timer.wait(link, wake) == Wake::Idle);

    L2capLink stalled;
    Peer slow(stalled);
    slow.negotiate();
    slow.start();
    CHECK(stalled.write(pcm, 960, 48000));
    Sdu p{};
    CHECK(stalled.take(p));
    CHECK(timer.wait(stalled, wake) == Wake::Timer);
    CHECK(stalled.session().state() == AVDTP_SRC_ABORTING);
    CHECK(stalled.session().tx_stats().cancelled == 1 && !stalled.complete(p.token, true));
    slow.pump();
    CHECK(timer.wait(stalled, wake) == Wake::Idle);

    L2capLink unanswered;
    CHECK(unanswered.connect(signal, true) && unanswered.take(p));
    const auto expiry = unanswered.next_deadline();
    CHECK(timer.wait(unanswered, wake) == Wake::Timer);
    CHECK(L2capLink::Clock::now() >= expiry && unanswered.session().state() == AVDTP_SRC_FAILED);
    CHECK(timer.wait(unanswered, wake) == Wake::Idle);
    CloseHandle(wake);
}

} // namespace

int main() {
    channels_and_rtp();
    expiry_and_reconnect();
    rejected_mtu_and_lost_start();
    peer_cancels_queued_start();
    windows_timer();
    std::printf("p2_l2cap_tests: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}

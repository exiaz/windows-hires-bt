#include "a2dp_session.h"

extern "C" {
#include "sim_sink.h"
}

#include <cstdio>
#include <deque>
#include <vector>

namespace {

int checks = 0;
int failures = 0;

void check(bool ok, const char* expr, int line) {
    ++checks;
    if (!ok) {
        ++failures;
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

using Packet = std::vector<uint8_t>;
const int16_t pcm[4096 * 2]{};

struct Link : a2dp::Transport {
    sim_sink sink{};
    std::deque<Packet> to_sink, to_source;
    std::vector<Packet> packets;
    uint64_t pending = 0;
    bool outgoing = false;
    bool signal_ok = true;
    bool media_ok = true;
    bool deferred = false;
    uint64_t token = 0;
    Packet in_flight;
    int closes = 0;
    a2dp::Session session;

    explicit Link(bool abr = false) : session(*this, abr) { reset_sink(); }

    void reset_sink() {
        sim_sink_init(&sink, [](void* ctx, const uint8_t* data, size_t size) {
            static_cast<Link*>(ctx)->to_source.emplace_back(data, data + size);
            return 0;
        }, this);
    }

    bool send_signal(const uint8_t* data, size_t size) override {
        if (!signal_ok) return false;
        to_sink.emplace_back(data, data + size);
        return true;
    }

    void open_media(uint64_t request, bool initiate) override {
        CHECK(!pending && request);
        pending = request;
        outgoing = initiate;
    }

    void close_media(uint64_t request) override {
        CHECK(request == pending);
        pending = 0;
        ++closes;
    }

    bool send_media(const uint8_t* data, size_t size) override {
        CHECK(pending && sink.streaming);
        if (!media_ok) return false;
        packets.emplace_back(data, data + size);
        return true;
    }

    a2dp::SendResult submit_media(uint64_t id, const uint8_t* data, size_t size) override {
        if (!deferred) return Transport::submit_media(id, data, size);
        CHECK(pending && sink.streaming && !token && id);
        if (!media_ok) return a2dp::SendResult::Failed;
        token = id;
        in_flight.assign(data, data + size);
        return a2dp::SendResult::Pending;
    }

    void cancel_media(uint64_t id) override {
        CHECK(token && id == token);
        token = 0;
        in_flight.clear();
    }

    bool complete(bool success = true) {
        const auto id = token;
        token = 0;
        if (success) packets.push_back(in_flight);
        in_flight.clear();
        return session.media_completed(id, success);
    }

    void drain() {
        for (size_t n = 0; token && n < session.kMaxPending; ++n) CHECK(complete());
        CHECK(!token && !session.queue_depth());
    }

    void pump() {
        for (int n = 0; n < 100; ++n) {
            if (!to_sink.empty()) {
                const auto& p = to_sink.front();
                sim_sink_on_signal(&sink, p.data(), p.size());
                to_sink.pop_front();
            } else if (!to_source.empty()) {
                const auto& p = to_source.front();
                CHECK(session.on_signal(p.data(), p.size()));
                to_source.pop_front();
            } else {
                return;
            }
        }
        CHECK(false);
    }

    void reject_start() {
        CHECK(to_sink.size() == 1 && to_sink.front().at(1) == AVDTP_START);
        if (to_sink.empty()) return;
        const uint8_t header = static_cast<uint8_t>((to_sink.front()[0] & 0xf0) | AVDTP_MSG_REJECT);
        const uint8_t reply[] = {header, AVDTP_START, SIM_SEID_LDAC << 2, AVDTP_ERR_BAD_STATE};
        to_sink.pop_front();
        CHECK(session.on_signal(reply, sizeof(reply)));
    }

    void negotiate() {
        CHECK(session.connect());
        pump();
        CHECK(pending && outgoing && sink.opened && !sink.streaming);
        CHECK(session.state() == AVDTP_SRC_WAIT_MEDIA);
    }

    void start(size_t mtu = 679) {
        CHECK(session.media_connected(pending, mtu));
        CHECK(session.state() == AVDTP_SRC_STARTING);
        CHECK(!session.write(pcm, 4096, session.config().sample_rate));
        pump();
        CHECK(sink.streaming && session.state() == AVDTP_SRC_STREAMING);
        CHECK(session.active_codec() == A2DP_SEL_NONE);
    }

    void verify_packets(uint8_t sync, uint32_t step, size_t mtu) const {
        CHECK(packets.size() > 1);
        uint32_t timestamp = 0;
        uint16_t seq = 0;
        for (const auto& p : packets) {
            CHECK(p.size() > 13 && p.size() <= mtu);
            if (p.size() <= 13) continue;
            CHECK(p[0] == 0x80 && p[13] == sync && p[12] >= 1 && p[12] <= 15);
            CHECK((p[2] * 256 + p[3]) == seq);
            CHECK(((uint32_t(p[4]) << 24) | (p[5] << 16) | (p[6] << 8) | p[7]) == timestamp);
            timestamp += step * p[12];
            ++seq;
        }
    }
};

void ldac_and_reconnect() {
    Link l;
    auto& s = l.session;
    CHECK(!s.write(pcm, 4096, 48000));
    l.negotiate();
    CHECK(s.config().codec == A2DP_SEL_LDAC && s.config().sample_rate == 48000);
    const auto first = l.pending;
    l.start();
    CHECK(!s.media_connected(first, 679));
    CHECK(!s.write(pcm, 4096, 44100));
    CHECK(!s.write(nullptr, 1, 48000));
    CHECK(s.write(pcm, 1, 48000));
    CHECK(l.packets.empty() && s.active_codec() == A2DP_SEL_NONE);
    CHECK(s.write(pcm, 4096, 48000));
    CHECK(s.active_codec() == A2DP_SEL_LDAC);
    const auto count = l.packets.size();
    CHECK(s.suspend());
    CHECK(!s.write(pcm, 4096, 48000));
    l.pump();
    CHECK(!l.sink.streaming && s.active_codec() == A2DP_SEL_NONE);
    CHECK(!s.write(pcm, 4096, 48000) && count == l.packets.size());
    CHECK(s.resume());
    l.pump();
    CHECK(s.active_codec() == A2DP_SEL_NONE);
    CHECK(s.write(pcm, 4096, 48000));
    CHECK(s.active_codec() == A2DP_SEL_LDAC);
    CHECK(s.close());
    l.pump();
    CHECK(l.closes == 1 && s.state() == AVDTP_SRC_IDLE);
    l.verify_packets(0xaa, 128, 679);

    l.reset_sink();
    l.packets.clear();
    l.sink.ldac.freq = LDAC_FREQ_96000;
    l.negotiate();
    CHECK(!s.media_connected(first, 679));
    CHECK(s.state() == AVDTP_SRC_WAIT_MEDIA && s.config().sample_rate == 96000);
    l.start(1500);
    CHECK(s.write(pcm, 4096, 96000));
    const auto before_disconnect = l.packets.size();
    s.disconnected();
    CHECK(l.closes == 2 && !l.pending && s.active_codec() == A2DP_SEL_NONE);
    CHECK(l.packets.size() == before_disconnect);
    l.verify_packets(0xaa, 256, 1024);
}

void fallback() {
    for (bool reject : {false, true}) {
        Link l;
        if (reject) l.sink.reject_ldac = 1;
        else l.sink.ldac.cm = LDAC_CM_DUAL | LDAC_CM_MONO;
        l.negotiate();
        CHECK(l.sink.config.codec == A2DP_SEL_SBC);
        CHECK(l.session.config().codec == A2DP_SEL_SBC);
        l.start(256);
        CHECK(l.session.write(pcm, 4095, 48000));
        CHECK(l.session.active_codec() == A2DP_SEL_SBC);
        CHECK(l.session.close());
        l.pump();
        l.verify_packets(0x9c, 128, 256);
    }
}

void peer_initiated() {
    Link l;
    l.sink.initiate = 1;
    sim_sink_connect(&l.sink);
    l.pump();
    CHECK(l.pending && !l.outgoing);
    l.start();
    CHECK(l.session.write(pcm, 4096, 48000));
    CHECK(l.session.active_codec() == A2DP_SEL_LDAC);
    const uint8_t abort[] = {0, AVDTP_ABORT, AVDTP_SRC_SEID_LDAC << 2};
    CHECK(l.session.on_signal(abort, sizeof(abort)));
    CHECK(l.closes == 1 && !l.pending && l.session.state() == AVDTP_SRC_IDLE);
    CHECK(!l.session.write(pcm, 4096, 48000));
}

void start_rejection_and_late_reply() {
    Link l;
    auto& s = l.session;
    l.negotiate();
    CHECK(s.media_connected(l.pending, 679));
    l.reject_start();
    CHECK(s.state() == AVDTP_SRC_OPEN && s.active_codec() == A2DP_SEL_NONE);
    CHECK(!s.write(pcm, 4096, 48000));
    CHECK(s.resume());
    l.pump();
    CHECK(s.write(pcm, 4096, 48000) && s.active_codec() == A2DP_SEL_LDAC);
    CHECK(s.suspend());
    l.pump();
    CHECK(s.resume());
    s.timeout();
    CHECK(l.closes == 1 && s.state() == AVDTP_SRC_ABORTING);
    l.pump(); // Start accepted too late, then Abort acknowledged.
    CHECK(s.state() == AVDTP_SRC_IDLE && s.active_codec() == A2DP_SEL_NONE);
    CHECK(l.closes == 1 && !s.write(pcm, 4096, 48000));

    l.negotiate();
    CHECK(s.media_connected(l.pending, 679));
    const uint8_t close[] = {0, AVDTP_CLOSE, AVDTP_SRC_SEID_LDAC << 2};
    CHECK(s.on_signal(close, sizeof(close)));
    CHECK(s.state() == AVDTP_SRC_IDLE && l.closes == 2);
    s.timeout();
    CHECK(s.state() == AVDTP_SRC_IDLE);
}

void cancel_during_close() {
    Link l;
    l.sink.has_ldac = 0;
    l.negotiate();
    l.start();
    CHECK(l.session.write(pcm, 1, 48000));
    CHECK(l.packets.empty());
    CHECK(l.session.close());
    CHECK(l.packets.size() == 1); // Local Close drains partial PCM.
    l.session.disconnected();
    CHECK(l.closes == 1 && l.session.state() == AVDTP_SRC_IDLE);
    Link next;
    next.sink.has_ldac = 0;
    next.negotiate();
    next.start(); // The previous session released the process-wide SBC encoder.
    CHECK(next.session.write(pcm, 1, 48000));
    next.session.disconnected();
    CHECK(next.packets.empty() && next.closes == 1);
}

void async_close_and_cancel() {
    Link l;
    l.deferred = true;
    auto& s = l.session;
    l.negotiate();
    l.start();
    CHECK(!s.abr_tick()); // Disabled unless the caller provides a clock.
    CHECK(s.write(pcm, 4096, 48000));
    CHECK(s.queue_depth() > 0 && s.tx_stats().submitted == 1);
    CHECK(s.active_codec() == A2DP_SEL_NONE && !s.tx_stats().completed);
    const auto first = l.token;
    CHECK(l.complete());
    CHECK(l.token != first && s.active_codec() == A2DP_SEL_LDAC);
    CHECK(!s.media_completed(first, true) && !s.media_timeout(first));
    CHECK(s.tx_stats().completed == 1);
    CHECK(s.close() && l.to_sink.empty());
    CHECK(!s.suspend() && !s.write(pcm, 1, 48000));
    l.drain();
    CHECK(s.state() == AVDTP_SRC_CLOSING);
    l.pump();
    CHECK(l.closes == 1 && s.tx_stats().completed == l.packets.size());
    l.verify_packets(0xaa, 128, 679);

    l.negotiate();
    l.start();
    CHECK(s.write(pcm, 4096, 48000));
    const auto cancelled = l.token;
    const auto backlog = s.queue_depth();
    CHECK(s.suspend());
    CHECK(!l.token && s.queue_depth() == 0 && s.tx_stats().dropped == backlog);
    l.pump();
    CHECK(s.resume());
    l.pump();
    CHECK(s.write(pcm, 4096, 48000));
    CHECK(!s.media_completed(cancelled, false) && l.token != cancelled);
    const auto previous = l.token;
    s.disconnected();
    CHECK(!l.token && s.tx_stats().cancelled == 2);
    l.reset_sink();
    l.negotiate();
    l.start();
    CHECK(s.write(pcm, 4096, 48000));
    CHECK(!s.media_completed(previous, true) && !s.media_timeout(previous));
    CHECK(s.active_codec() == A2DP_SEL_NONE && l.token != previous);
    CHECK(s.close() && s.media_timeout(l.token));
    CHECK(s.state() == AVDTP_SRC_ABORTING && !l.token && s.tx_stats().cancelled == 3);
    l.pump();
    CHECK(l.closes == 3 && s.state() == AVDTP_SRC_IDLE);
}

void tx_failures() {
    for (bool fail_next : {false, true}) {
        Link l;
        l.deferred = true;
        l.negotiate();
        l.start();
        auto& s = l.session;
        CHECK(s.write(pcm, 4096, 48000));
        const auto queued = s.queue_depth();
        l.media_ok = false;
        CHECK(!l.complete(fail_next));
        CHECK(!l.token && !s.queue_depth() && s.state() == AVDTP_SRC_ABORTING);
        const auto& stats = s.tx_stats();
        CHECK(stats.submitted == (fail_next ? 2u : 1u) && stats.failed == 1);
        CHECK(stats.completed == (fail_next ? 1u : 0u) && stats.cancelled == 0);
        CHECK(stats.dropped + stats.completed == queued);
        l.pump();
    }

    Link l;
    l.deferred = true;
    l.sink.has_ldac = 0;
    l.negotiate();
    l.start(160); // One SBC frame per packet.
    auto& s = l.session;
    CHECK(s.write(pcm, 4096, 48000));
    CHECK(s.queue_depth() == s.kMaxPending - 1 && l.token);
    CHECK(!s.write(pcm, 128, 48000));
    CHECK(!s.queue_depth() && !l.token && s.tx_stats().cancelled == 1);
    CHECK(s.tx_stats().dropped == s.kMaxPending && !s.tx_stats().completed);
    CHECK(s.state() == AVDTP_SRC_ABORTING);
    l.pump();
}

size_t first_frame_size(const Packet& packet) {
    if (packet.size() < 16 || packet[13] != 0xaa) return 0;
    const unsigned header = (packet[14] << 8) | packet[15];
    return ((header >> 2) & 511) + 4;
}

void simulated_radio() {
    Link l(true);
    l.deferred = true;
    l.negotiate();
    l.start();
    auto& s = l.session;
    // 960 stereo frames at 48 kHz per tick. Keep one send in flight even
    // on a healthy link, then stall completions for 100 ms and recover.
    size_t peak = 0;
    size_t normal = 0;
    size_t congested = 0;
    int recovery_ms = 0;
    for (int tick = 0; tick < 2000; ++tick) {
        CHECK(s.write(pcm, 960, 48000));
        if (tick < 100 || tick >= 105) {
            while (l.token && s.queue_depth()) CHECK(l.complete());
        }
        if (s.queue_depth() > peak) peak = s.queue_depth();
        CHECK(s.abr_tick());
        if (tick == 99) normal = first_frame_size(l.in_flight);
        if (tick == 105) congested = first_frame_size(l.in_flight);
        if (tick > 105 && first_frame_size(l.in_flight) >= normal) {
            recovery_ms = (tick - 105) * ldac::kAbrIntervalMs;
            break;
        }
    }
    const auto recovered = first_frame_size(l.in_flight);
    std::printf("LDAC 48 kHz: %zu -> %zu -> %zu bytes/frame, peak queue %zu, recovery %d ms\n",
                normal, congested, recovered, peak, recovery_ms);
    CHECK(peak > 1 && peak < s.kMaxPending);
    CHECK(normal == 220 && congested > 0 && congested < normal);
    CHECK(recovery_ms > 0 && recovered >= normal);
    CHECK(s.close());
    l.drain();
    l.pump();
    CHECK(!s.tx_stats().failed && !s.tx_stats().dropped && !s.tx_stats().cancelled);
    CHECK(s.tx_stats().submitted == s.tx_stats().completed);
    l.verify_packets(0xaa, 128, 679);
}

void bandwidth_limit(bool adaptive) {
    Link l(adaptive);
    l.deferred = true;
    l.negotiate();
    l.start();
    auto& s = l.session;
    // 450 kbit/s of simulated RTP capacity for 3 s, below fixed 48 kHz SQ.
    // Spend each tick's byte budget on the actual SDU, including partial sends.
    size_t remaining = 0;
    for (int tick = 0; tick < 150; ++tick) {
        if (!s.write(pcm, 960, 48000)) break;
        size_t budget = 450 * ldac::kAbrIntervalMs / 8;
        while (l.token && budget) {
            if (!remaining) remaining = l.in_flight.size();
            if (remaining > budget) {
                remaining -= budget;
                break;
            }
            budget -= remaining;
            remaining = 0;
            CHECK(l.complete());
        }
        if (adaptive) CHECK(s.abr_tick());
    }
    const auto& stats = s.tx_stats();
    if (adaptive) {
        CHECK(s.active_codec() == A2DP_SEL_LDAC && !stats.dropped && !stats.failed);
        CHECK(s.close());
        l.drain();
        CHECK(stats.completed == stats.submitted && !stats.cancelled);
        l.verify_packets(0xaa, 128, 679);
    } else {
        CHECK(s.state() == AVDTP_SRC_ABORTING && stats.dropped == s.kMaxPending);
        CHECK(!l.token && !s.queue_depth() && stats.cancelled == 1);
    }
    std::printf("450 kbit/s, ABR %s: completed %llu, dropped %llu, cancelled %llu\n",
                adaptive ? "on" : "off", static_cast<unsigned long long>(stats.completed),
                static_cast<unsigned long long>(stats.dropped),
                static_cast<unsigned long long>(stats.cancelled));
    l.pump();
    CHECK(s.state() == AVDTP_SRC_IDLE);
}

void interrupted_drain() {
    Link l;
    l.deferred = true;
    l.negotiate();
    l.start();
    auto& s = l.session;
    CHECK(s.write(pcm, 4096, 48000) && s.close());
    const uint8_t suspend[] = {0, AVDTP_SUSPEND, AVDTP_SRC_SEID_LDAC << 2};
    CHECK(s.on_signal(suspend, sizeof(suspend)));
    CHECK(!l.token && !s.queue_depth() && s.tx_stats().cancelled == 1);
    CHECK(s.state() == AVDTP_SRC_CLOSING && !s.resume());
    l.pump();
    CHECK(l.closes == 1 && s.state() == AVDTP_SRC_IDLE);
}

void failures_and_timeout() {
    for (bool sbc_only : {false, true}) {
        Link l;
        l.sink.has_ldac = !sbc_only;
        l.negotiate();
        CHECK(!l.session.media_connected(l.pending, sbc_only ? 30 : 678));
        CHECK(l.session.state() == AVDTP_SRC_ABORTING);
        CHECK(l.to_sink.size() == 1 && l.to_sink.front().at(1) == AVDTP_ABORT);
        l.pump();
        CHECK(l.closes == 1 && l.packets.empty() && !l.sink.opened);
    }
    Link l;
    auto& s = l.session;
    CHECK(!s.on_signal(nullptr, 2));
    CHECK(s.connect());
    l.signal_ok = false; // DISCOVER succeeds, but GET_ALL_CAPABILITIES fails.
    auto& p = l.to_sink.front();
    sim_sink_on_signal(&l.sink, p.data(), p.size());
    l.to_sink.pop_front();
    CHECK(!s.on_signal(l.to_source.front().data(), l.to_source.front().size()));
    l.to_source.pop_front();
    CHECK(s.state() == AVDTP_SRC_IDLE);
    l.signal_ok = true;
    l.negotiate();
    s.timeout();
    l.pump();
    CHECK(l.closes == 1 && s.state() == AVDTP_SRC_IDLE);
    l.negotiate();
    l.start();
    l.media_ok = false;
    CHECK(!s.write(pcm, 4096, 48000));
    CHECK(s.active_codec() == A2DP_SEL_NONE && l.packets.empty());
    CHECK(!s.write(pcm, 4096, 48000));
    l.pump();
    CHECK(l.closes == 2 && s.state() == AVDTP_SRC_IDLE);
}

} // namespace

int main() {
    ldac_and_reconnect();
    fallback();
    peer_initiated();
    start_rejection_and_late_reply();
    cancel_during_close();
    failures_and_timeout();
    async_close_and_cancel();
    tx_failures();
    simulated_radio();
    bandwidth_limit(false);
    bandwidth_limit(true);
    interrupted_drain();
    std::printf("p2_session_tests: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}

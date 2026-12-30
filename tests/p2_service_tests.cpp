#include "service_engine.h"

extern "C" {
#include "sim_sink.h"
}

#include <cstdio>
#include <cstdlib>
#include <vector>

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

constexpr UINT64 kOwner = 42;
constexpr UINT64 kSession = 100;

struct SimHarness {
    whbt::OfflineDriver driver;
    whbt::OfflineServiceDriver adapter;
    a2dp::L2capLink::Time now{};
    whbt::ServiceEngine engine;
    sim_sink sink{};
    UINT16 next_sig_cid = 0x41;
    UINT16 next_media_cid = 0x51;
    size_t packets_delivered = 0;
    uint8_t last_sync_byte = 0;

    explicit SimHarness(bool enable_abr = false, bool reject_ldac = false)
        : driver({kOwner, kSession, 0, 0, 0, 0, 0}),
          adapter(driver, kOwner),
          engine(enable_abr, [this] { return now; }) {
        sim_sink_init(&sink, [](void* ctx, const uint8_t* data, size_t size) {
            auto* self = static_cast<SimHarness*>(ctx);
            return self->driver.receive_signal(data, size) ? 0 : -1;
        }, this);
        sink.reject_ldac = reject_ldac ? 1 : 0;
    }

    void pump_driver_and_peer(bool complete_media = true) {
        if (driver.consume_open_signal_request()) {
            CHECK(driver.open_signal_channel(next_sig_cid++, 672));
        }
        if (driver.consume_open_media_request()) {
            CHECK(driver.open_media_channel(next_media_cid++, 679));
        }
        whbt::Buffer sdu;
        while (driver.take_signal(sdu)) {
            sim_sink_on_signal(&sink, sdu.data(), sdu.size());
        }
        if (complete_media && !driver.pending_data().empty()) {
            WHBT_STATUS st{};
            CHECK(adapter.query(st) == WhbtOk);
            if (st.pending_token) {
                const auto& rtp = driver.pending_data();
                CHECK(rtp.size() > 13 && rtp[0] == 0x80 && rtp[1] == 96);
                last_sync_byte = rtp[13];
                if (driver.post(kSession, st.pending_token, true)) {
                    ++packets_delivered;
                }
            }
        }
    }

    void drive(int steps = 24, bool complete_media = true) {
        for (int i = 0; i < steps; ++i) {
            engine.step();
            pump_driver_and_peer(complete_media);
        }
    }
};

void test_pcm_ring() {
    whbt::PcmRingBuffer ring(whbt::PcmRingBuffer::kLowLatencyFrames);
    CHECK(ring.capacity() == 960 && ring.size() == 0);
    std::vector<int16_t> in(1200 * 2);
    for (size_t i = 0; i < in.size(); ++i) in[i] = static_cast<int16_t>(i);
    CHECK(ring.push(in.data(), 1200) == 960);
    CHECK(ring.size() == 960 && ring.overrun_frames() == 240);

    std::vector<int16_t> out(500 * 2, 0);
    CHECK(ring.pop(out.data(), 500) == 500 && ring.underrun_events() == 0);
    CHECK(out[0] == 0 && out[1] == 1 && out[999] == 999);
    CHECK(ring.size() == 460);

    std::vector<int16_t> out2(500 * 2, 0);
    CHECK(ring.pop(out2.data(), 500) == 460 && ring.underrun_events() == 1);
    CHECK(ring.size() == 0);

    ring.set_capacity(whbt::PcmRingBuffer::kHighQualityFrames);
    CHECK(ring.capacity() == 1920);
    CHECK(ring.push(in.data(), 1200) == 1200);
    ring.clear();
    CHECK(ring.size() == 0);
}

void test_pc_initiated_ldac_and_profiles() {
    SimHarness h(false, false);
    CHECK(h.engine.attach(h.adapter, true));
    h.drive(32);
    CHECK(h.engine.snapshot().state == whbt::ConnectionState::Streaming);
    CHECK(h.engine.snapshot().active_codec == A2DP_SEL_NONE); // No RTP sent yet.

    // Switch listening profile live without dropping stream.
    h.engine.set_profile(whbt::ListeningProfile::LowLatency);
    CHECK(h.engine.snapshot().profile == whbt::ListeningProfile::LowLatency);
    CHECK(h.engine.pcm_ring().capacity() == whbt::PcmRingBuffer::kLowLatencyFrames);

    const std::vector<int16_t> pcm(960 * 2, 0);
    CHECK(h.engine.push_pcm(pcm.data(), 960, 44100) == 0); // Wrong rate rejected.
    CHECK(h.engine.push_pcm(pcm.data(), 960, 48000) == 960);
    h.drive(24);
    CHECK(h.packets_delivered >= 2 && h.last_sync_byte == 0xaa);
    CHECK(h.engine.snapshot().active_codec == A2DP_SEL_LDAC);
    CHECK(h.engine.snapshot().sample_rate == 48000);
    CHECK(h.engine.snapshot().target_bitrate_kbps == 660);

    // Zero notifications on initial connect.
    whbt::CodecNotification notif{};
    CHECK(!h.engine.take_notification(notif));

    // Graceful close drains remaining audio and returns to ConnectedIdle.
    CHECK(h.engine.close());
    h.drive(32);
    CHECK(h.engine.link().session().state() == AVDTP_SRC_IDLE);
    CHECK(h.engine.snapshot().state == whbt::ConnectionState::ConnectedIdle);
    CHECK(!h.engine.take_notification(notif));
}

void test_link_drop_waits_for_open_signal() {
    SimHarness h;
    CHECK(!h.engine.open_signal()); // Not attached.
    CHECK(h.engine.attach(h.adapter, true));
    h.drive(32);
    CHECK(h.engine.snapshot().state == whbt::ConnectionState::Streaming);

    h.driver.close_signal_channel();
    h.drive(8);
    CHECK(h.engine.snapshot().state == whbt::ConnectionState::Disconnected);
    CHECK(!h.driver.consume_open_signal_request()); // The engine does not page a headset that left.

    CHECK(h.engine.open_signal());
    CHECK(h.engine.open_signal()); // A second request while the open is in progress is safe.
    h.sink = {};
    sim_sink_init(&h.sink, [](void* ctx, const uint8_t* data, size_t size) {
        return static_cast<SimHarness*>(ctx)->driver.receive_signal(data, size) ? 0 : -1;
    }, &h);
    h.drive(32);
    CHECK(h.engine.snapshot().state == whbt::ConnectionState::Streaming);
}

void test_late_media_open() {
    SimHarness h;
    CHECK(h.engine.attach(h.adapter, true));
    bool requested = false;
    for (int i = 0; i < 32 && !requested; ++i) {
        h.engine.step();
        requested = h.driver.consume_open_media_request();
        if (!requested) h.pump_driver_and_peer();
    }
    CHECK(requested && h.engine.link().media_request());
    h.now += std::chrono::seconds(6);
    h.drive(8);
    CHECK(!h.engine.link().media_request());
    CHECK(h.driver.open_media_channel(0x53, 679));
    h.drive(2);
    WHBT_STATUS status{};
    CHECK(h.adapter.query(status) == WhbtOk && !status.media_cid);
    CHECK(h.engine.request_renegotiation());
    h.drive(32);
    CHECK(h.engine.snapshot().state == whbt::ConnectionState::Streaming);
}

void test_headset_initiated_reconnect() {
    SimHarness h(false, false);
    CHECK(h.engine.attach(h.adapter, false));
    CHECK(h.engine.snapshot().state == whbt::ConnectionState::Disconnected);

    // Headset initiates signaling connection -> surfaced via WHBT_WAIT_EVENT.
    CHECK(h.driver.open_signal_channel(0x42, 672));
    h.sink.initiate = 1;
    sim_sink_connect(&h.sink);
    h.drive(24);
    CHECK(h.engine.link().session().state() == AVDTP_SRC_WAIT_MEDIA);
    CHECK(!h.engine.link().initiate_media());

    // Headset initiates media channel -> surfaced via WHBT_WAIT_EVENT.
    CHECK(h.driver.open_media_channel(0x52, 679));
    h.drive(24);
    CHECK(h.engine.snapshot().state == whbt::ConnectionState::Streaming);

    const std::vector<int16_t> pcm(960 * 2, 0);
    CHECK(h.engine.push_pcm(pcm.data(), 960, 48000) == 960);
    h.drive(24);
    CHECK(h.engine.snapshot().active_codec == A2DP_SEL_LDAC && h.packets_delivered >= 2);
}

void test_abr_zero_notifications_and_codec_switch_dedup() {
    // 1. ABR bitrate swings must emit ZERO notifications.
    SimHarness abr(true, false);
    CHECK(abr.engine.attach(abr.adapter, true));
    abr.drive(32);
    const std::vector<int16_t> pcm(960 * 2, 0);
    uint32_t min_bitrate = 9999;
    uint32_t max_bitrate = 0;
    for (int tick = 0; tick < 30; ++tick) {
        CHECK(abr.engine.push_pcm(pcm.data(), 960, 48000) == 960);
        const bool stall = (tick >= 8 && tick < 13);
        abr.drive(stall ? 2 : 8, !stall);
        abr.now += a2dp::L2capLink::interval;
        abr.engine.step();
        const uint32_t br = abr.engine.snapshot().target_bitrate_kbps;
        if (br > 0) {
            if (br < min_bitrate) min_bitrate = br;
            if (br > max_bitrate) max_bitrate = br;
        }
    }
    CHECK(max_bitrate == 660 && min_bitrate > 0 && min_bitrate < max_bitrate);
    whbt::CodecNotification notif{};
    CHECK(!abr.engine.take_notification(notif));

    // 2. Confirmed LDAC -> SBC fallback on the same session emits EXACTLY 1 notification.
    SimHarness sw(false, false);
    CHECK(sw.engine.attach(sw.adapter, true));
    sw.drive(32);
    CHECK(sw.engine.push_pcm(pcm.data(), 960, 48000) == 960);
    sw.drive(24);
    CHECK(sw.engine.snapshot().active_codec == A2DP_SEL_LDAC);
    CHECK(!sw.engine.take_notification(notif));

    // Close stream, simulate peer rejecting LDAC on renegotiation, stream SBC.
    CHECK(sw.engine.close());
    sw.drive(32);
    CHECK(sw.engine.link().session().state() == AVDTP_SRC_IDLE);
    sw.driver.close_signal_channel();
    sw.drive(8);
    sw.sink.reject_ldac = 1;
    CHECK(sw.driver.open_signal_channel(0x45, 672));
    sw.drive(32);
    CHECK(sw.engine.snapshot().state == whbt::ConnectionState::Streaming);
    CHECK(sw.engine.push_pcm(pcm.data(), 960, 48000) == 960);
    sw.drive(24);
    CHECK(sw.engine.snapshot().active_codec == A2DP_SEL_SBC && sw.last_sync_byte == 0x9c);
    CHECK(sw.engine.take_notification(notif));
    CHECK(notif.session_id == kSession &&
          notif.previous_codec == A2DP_SEL_LDAC &&
          notif.new_codec == A2DP_SEL_SBC && !notif.reason.empty());
    // Additional SBC packets must NOT emit duplicate notifications.
    CHECK(sw.engine.push_pcm(pcm.data(), 960, 48000) == 960);
    sw.drive(24);
    CHECK(!sw.engine.take_notification(notif));
}

void test_device_removal_clears_stale_pcm_and_recovers() {
    SimHarness h(false, false);
    CHECK(h.engine.attach(h.adapter, true));
    h.drive(32);
    const std::vector<int16_t> pcm(1500 * 2, 123);
    CHECK(h.engine.push_pcm(pcm.data(), 1500, 48000) == 1500);
    // Step once without completing media so both kernel in-flight and PCM ring have data.
    h.engine.step();
    CHECK(h.engine.pcm_ring().size() > 0 && !h.driver.pending_data().empty());

    // Simulate surprise device removal mid-stream.
    h.adapter.simulate_removal();
    CHECK(!h.engine.step());
    CHECK(h.engine.snapshot().state == whbt::ConnectionState::Disconnected);
    CHECK(h.engine.snapshot().active_codec == A2DP_SEL_NONE);
    CHECK(h.engine.pcm_ring().size() == 0); // Zero stale PCM retained!
    CHECK(h.engine.push_pcm(pcm.data(), 100, 48000) == 0);

    // WinDeviceDriver refuses nonexistent path cleanly.
    whbt::WinDeviceDriver win;
    CHECK(!win.open(L"\\\\.\\NonExistentWhbtTestDevice"));
    CHECK(!win.is_open());
}
} // namespace

int main() {
    test_pcm_ring();
    test_pc_initiated_ldac_and_profiles();
    test_headset_initiated_reconnect();
    test_link_drop_waits_for_open_signal();
    test_late_media_open();
    test_abr_zero_notifications_and_codec_switch_dedup();
    test_device_removal_clears_stale_pcm_and_recovers();
    std::printf("%d checks, service engine passed\n", checks);
    return 0;
}

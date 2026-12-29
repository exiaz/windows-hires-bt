#include "ldac_stream.h"
#include "sbc_stream.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool cond, const char* expr, int line) {
    ++g_checks;
    if (!cond) {
        ++g_failures;
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

uint16_t rd16be(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8u) | p[1]);
}

uint32_t rd32be(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24u) |
           (static_cast<uint32_t>(p[1]) << 16u) |
           (static_cast<uint32_t>(p[2]) << 8u) |
           p[3];
}

struct RtpValidator {
    uint32_t expected_ssrc = 0;
    uint32_t expected_step = 128;
    size_t max_mtu = 679;
    uint32_t packet_count = 0;
    uint64_t total_frames = 0;
    std::vector<size_t> frame_sizes;

    bool inspect_ldac(const uint8_t* pkt, size_t len, uint32_t sample_rate) {
        if (len <= 13u || len > max_mtu) {
            return false;
        }
        const uint8_t ver = pkt[0];
        const uint8_t pt = pkt[1];
        const uint16_t seq = rd16be(pkt + 2);
        const uint32_t ts = rd32be(pkt + 4);
        const uint32_t ssrc = rd32be(pkt + 8);
        const uint8_t nframes = static_cast<uint8_t>(pkt[12] & 0x0Fu);

        CHECK(ver == 0x80u);
        CHECK(pt == 96u);
        CHECK(seq == static_cast<uint16_t>(packet_count & 0xFFFFu));
        CHECK(ssrc == expected_ssrc);
        CHECK(nframes >= 1u && nframes <= 15u);
        CHECK(ts == static_cast<uint32_t>(total_frames * expected_step));

        size_t pos = 13u;
        const uint8_t expected_rate_id =
            sample_rate == 44100u ? 0u :
            sample_rate == 48000u ? 1u :
            sample_rate == 88200u ? 2u : 3u;

        for (uint8_t i = 0; i < nframes; ++i) {
            CHECK(pos + 3u <= len);
            CHECK(pkt[pos] == 0xAAu);
            const uint16_t hdr = rd16be(pkt + pos + 1u);
            CHECK((hdr >> 13u) == expected_rate_id);
            const size_t flen = static_cast<size_t>((hdr >> 2u) & 511u) + 4u;
            CHECK(pos + flen <= len);
            frame_sizes.push_back(flen);
            pos += flen;
        }
        CHECK(pos == len);
        packet_count += 1u;
        total_frames += nframes;
        return true;
    }

    bool inspect_sbc(const uint8_t* pkt, size_t len, size_t expected_frame_len) {
        if (len <= 13u || len > max_mtu) {
            return false;
        }
        const uint8_t ver = pkt[0];
        const uint8_t pt = pkt[1];
        const uint16_t seq = rd16be(pkt + 2);
        const uint32_t ts = rd32be(pkt + 4);
        const uint32_t ssrc = rd32be(pkt + 8);
        const uint8_t nframes = static_cast<uint8_t>(pkt[12] & 0x0Fu);

        CHECK(ver == 0x80u);
        CHECK(pt == 96u);
        CHECK(seq == static_cast<uint16_t>(packet_count & 0xFFFFu));
        CHECK(ssrc == expected_ssrc);
        CHECK(nframes >= 1u && nframes <= 15u);
        CHECK(ts == static_cast<uint32_t>(total_frames * expected_step));
        CHECK(len == 13u + static_cast<size_t>(nframes) * expected_frame_len);

        for (uint8_t i = 0; i < nframes; ++i) {
            const size_t pos = 13u + static_cast<size_t>(i) * expected_frame_len;
            CHECK(pkt[pos] == 0x9Cu);
            frame_sizes.push_back(expected_frame_len);
        }
        packet_count += 1u;
        total_frames += nframes;
        return true;
    }
};

std::vector<int16_t> make_sine_s16(uint32_t rate, size_t frames, double freq = 440.0) {
    std::vector<int16_t> out(frames * 2u);
    constexpr double kTwoPi = 6.28318530717958647692;
    for (size_t i = 0; i < frames; ++i) {
        const double v = std::sin(kTwoPi * freq * static_cast<double>(i) / static_cast<double>(rate));
        const auto s = static_cast<int16_t>(std::lround(4096.0 * v));
        out[i * 2u] = s;
        out[i * 2u + 1u] = s;
    }
    return out;
}

std::vector<uint8_t> make_sine_s24(uint32_t rate, size_t frames, double freq = 440.0) {
    std::vector<uint8_t> out(frames * 6u);
    constexpr double kTwoPi = 6.28318530717958647692;
    for (size_t i = 0; i < frames; ++i) {
        const double v = std::sin(kTwoPi * freq * static_cast<double>(i) / static_cast<double>(rate));
        const auto s = static_cast<int32_t>(std::lround(262144.0 * v));
        for (size_t ch = 0; ch < 2u; ++ch) {
            const size_t off = i * 6u + ch * 3u;
            out[off] = static_cast<uint8_t>(s & 0xFF);
            out[off + 1u] = static_cast<uint8_t>((s >> 8) & 0xFF);
            out[off + 2u] = static_cast<uint8_t>((s >> 16) & 0xFF);
        }
    }
    return out;
}

void test_ldac_validation_and_lifecycle() {
    auto noop = [](const uint8_t*, size_t) { return true; };

    {
        ldac::LdacStream s;
        ldac::StreamConfig cfg;
        CHECK(!s.open(cfg, nullptr));
        CHECK(s.has_failed());
        CHECK(!s.last_error().empty());
        CHECK(!s.open(cfg, noop));
    }
    {
        ldac::LdacStream s;
        ldac::StreamConfig cfg;
        cfg.channels = 1;
        CHECK(!s.open(cfg, noop));
        CHECK(s.has_failed());
    }
    {
        ldac::LdacStream s;
        ldac::StreamConfig cfg;
        cfg.sample_rate = 32000;
        CHECK(!s.open(cfg, noop));
        CHECK(s.has_failed());
    }
    {
        ldac::LdacStream s;
        ldac::StreamConfig cfg;
        cfg.mtu = 678;
        CHECK(!s.open(cfg, noop));
        CHECK(s.has_failed());
    }
    {
        ldac::LdacStream s;
        ldac::StreamConfig cfg;
        cfg.mtu = 1025;
        CHECK(!s.open(cfg, noop));
        CHECK(s.has_failed());
    }
    {
        ldac::LdacStream s;
        ldac::StreamConfig cfg;
        cfg.ssrc = 0;
        CHECK(!s.open(cfg, noop));
        CHECK(s.has_failed());
    }

    // Empty stream finishes cleanly and blocks reuse.
    {
        ldac::LdacStream s;
        ldac::StreamConfig cfg;
        CHECK(s.open(cfg, noop));
        CHECK(s.is_open());
        CHECK(s.write(nullptr, 0));
        CHECK(s.finish());
        CHECK(s.is_finished());
        CHECK(s.stats().packets_emitted == 0u);
        const int16_t dummy[2] = {0, 0};
        CHECK(!s.write(dummy, 1));
        CHECK(!s.set_quality(ldac::Quality::Hq));
        CHECK(!s.finish());
        CHECK(!s.open(cfg, noop));
    }

    // Null buffer with non-zero frames fails cleanly and blocks reuse.
    {
        ldac::LdacStream s;
        ldac::StreamConfig cfg;
        CHECK(s.open(cfg, noop));
        CHECK(!s.write(nullptr, 16));
        CHECK(s.has_failed());
        CHECK(!s.last_error().empty());
        CHECK(!s.finish());
    }

    // Mode guards: ABR vs manual quality change.
    {
        ldac::LdacStream s;
        ldac::StreamConfig cfg;
        cfg.enable_abr = false;
        CHECK(s.open(cfg, noop));
        CHECK(!s.abr_tick(0));
        CHECK(s.has_failed());
    }
    {
        ldac::LdacStream s;
        ldac::StreamConfig cfg;
        cfg.enable_abr = true;
        CHECK(s.open(cfg, noop));
        CHECK(!s.set_quality(ldac::Quality::Mq));
        CHECK(s.has_failed());
    }
}

void test_ldac_reload_and_format_change() {
    // 1) Reload (no-op set_quality) and live quality transitions mid-partial-buffer at 48 kHz S16LE.
    {
        ldac::LdacStream s;
        ldac::StreamConfig cfg;
        cfg.sample_rate = 48000;
        cfg.format = ldac::SampleFormat::S16LE;
        cfg.quality = ldac::Quality::Sq;
        cfg.mtu = ldac::kMinMtu;
        cfg.ssrc = 0x11223344u;

        RtpValidator v;
        v.expected_ssrc = cfg.ssrc;
        v.expected_step = 128;
        v.max_mtu = cfg.mtu;

        CHECK(s.open(cfg, [&](const uint8_t* p, size_t n) { return v.inspect_ldac(p, n, cfg.sample_rate); }));

        const auto pcm = make_sine_s16(48000, 4800);
        // Feed non-128-aligned slices, call no-op set_quality(Sq) simulating settings reload,
        // then switch HQ -> MQ -> SQ without resetting RTP sequence or timestamp.
        CHECK(s.write(pcm.data(), 1003));
        CHECK(s.set_quality(ldac::Quality::Sq));
        CHECK(s.write(pcm.data() + 1003 * 2, 1003));
        CHECK(s.set_quality(ldac::Quality::Hq));
        CHECK(s.write(pcm.data() + 2006 * 2, 1003));
        CHECK(s.set_quality(ldac::Quality::Mq));
        CHECK(s.write(pcm.data() + 3009 * 2, 1003));
        CHECK(s.set_quality(ldac::Quality::Sq));
        CHECK(s.write(pcm.data() + 4012 * 2, 4800 - 4012));
        CHECK(s.finish());

        CHECK(v.packet_count == s.stats().packets_emitted);
        CHECK(v.total_frames == s.stats().frames_encoded);
        CHECK(v.total_frames >= 38u && v.total_frames <= 39u);

        bool saw_110 = false, saw_220 = false, saw_330 = false;
        for (size_t flen : v.frame_sizes) {
            saw_110 |= (flen == 110u);
            saw_220 |= (flen == 220u);
            saw_330 |= (flen == 330u);
        }
        CHECK(saw_110 && saw_220 && saw_330);
    }

    // 2) Format change to 96 kHz packed S24LE at MTU 1024 in a fresh session.
    {
        ldac::LdacStream s;
        ldac::StreamConfig cfg;
        cfg.sample_rate = 96000;
        cfg.format = ldac::SampleFormat::S24LE;
        cfg.quality = ldac::Quality::Hq;
        cfg.mtu = ldac::kMaxMtu;
        cfg.ssrc = 0x55667788u;

        RtpValidator v;
        v.expected_ssrc = cfg.ssrc;
        v.expected_step = 256;
        v.max_mtu = cfg.mtu;

        CHECK(s.open(cfg, [&](const uint8_t* p, size_t n) { return v.inspect_ldac(p, n, cfg.sample_rate); }));
        const auto pcm = make_sine_s24(96000, 9607);
        size_t offset = 0;
        while (offset < 9607u) {
            const size_t step = (9607u - offset) < 173u ? (9607u - offset) : 173u;
            CHECK(s.write(pcm.data() + offset * 6u, step));
            offset += step;
        }
        CHECK(s.finish());
        CHECK(v.packet_count == s.stats().packets_emitted);
        CHECK(v.total_frames >= 38u && v.total_frames <= 39u);
    }
}

void test_ldac_callback_failure_and_no_backlog() {
    ldac::LdacStream s;
    ldac::StreamConfig cfg;
    cfg.sample_rate = 48000;
    cfg.quality = ldac::Quality::Sq;

    uint32_t calls = 0;
    CHECK(s.open(cfg, [&](const uint8_t*, size_t) {
        ++calls;
        return calls < 3u;
    }));

    const auto pcm = make_sine_s16(48000, 4800);
    CHECK(!s.write(pcm.data(), pcm.size() / 2u));
    CHECK(s.has_failed());
    CHECK(calls == 3u);
    CHECK(!s.last_error().empty());

    // Repeated writes after failure must fail immediately with zero extra callbacks.
    for (int i = 0; i < 16; ++i) {
        CHECK(!s.write(pcm.data(), 256));
    }
    CHECK(!s.finish());
    CHECK(calls == 3u);
}

void test_sbc_validation_and_singleton_guard() {
    auto noop = [](const uint8_t*, size_t) { return true; };

    {
        sbc::SbcStream s;
        sbc::StreamConfig cfg;
        CHECK(!s.open(cfg, nullptr));
        CHECK(s.has_failed());
    }
    {
        sbc::SbcStream s;
        sbc::StreamConfig cfg;
        cfg.sample_rate = 96000;
        CHECK(!s.open(cfg, noop));
        CHECK(s.has_failed());
    }
    {
        sbc::SbcStream s;
        sbc::StreamConfig cfg;
        cfg.bitpool = 1;
        CHECK(!s.open(cfg, noop));
        CHECK(s.has_failed());
    }
    {
        sbc::SbcStream s;
        sbc::StreamConfig cfg;
        cfg.bitpool = 54;
        CHECK(!s.open(cfg, noop));
        CHECK(s.has_failed());
    }
    {
        sbc::SbcStream s;
        sbc::StreamConfig cfg;
        // 16 blocks, 8 subbands, joint stereo, bitpool 53 => 119 bytes + 13 header = 132 minimum.
        cfg.mtu = 131;
        CHECK(!s.open(cfg, noop));
        CHECK(s.has_failed());
    }
    {
        sbc::SbcStream s;
        sbc::StreamConfig cfg;
        cfg.ssrc = 0;
        CHECK(!s.open(cfg, noop));
        CHECK(s.has_failed());
    }

    // Single active instance guard (global filterbank state in AOSP sbc_encoder).
    {
        sbc::SbcStream first;
        sbc::SbcStream second;
        sbc::StreamConfig cfg;
        CHECK(first.open(cfg, noop));
        CHECK(!second.open(cfg, noop));
        CHECK(second.has_failed());
        CHECK(first.finish());

        sbc::SbcStream third;
        CHECK(third.open(cfg, noop));
        CHECK(third.finish());
    }
}

void test_sbc_encoding_and_errors() {
    for (uint32_t rate : {44100u, 48000u}) {
        const size_t total_samples = static_cast<size_t>(rate) + 7u;
        const auto tone_pcm = make_sine_s16(rate, total_samples, 440.0);
        const std::vector<int16_t> silence_pcm(total_samples * 2u, 0);

        std::vector<uint8_t> tone_bytes;
        std::vector<uint8_t> silence_bytes;

        const auto t0 = std::chrono::steady_clock::now();
        {
            sbc::SbcStream s;
            sbc::StreamConfig cfg;
            cfg.sample_rate = rate;
            cfg.channel_mode = sbc::ChannelMode::JointStereo;
            cfg.blocks = 16;
            cfg.subbands = 8;
            cfg.bitpool = 53;
            cfg.mtu = sbc::kDefaultMtu;
            cfg.ssrc = 0xAABB0000u | (rate & 0xFFFFu);

            RtpValidator v;
            v.expected_ssrc = cfg.ssrc;
            v.expected_step = 128;
            v.max_mtu = cfg.mtu;

            CHECK(s.open(cfg, [&](const uint8_t* p, size_t n) {
                tone_bytes.insert(tone_bytes.end(), p, p + n);
                return v.inspect_sbc(p, n, s.frame_length());
            }));
            CHECK(s.frame_length() == 119u);
            CHECK(s.samples_per_frame() == 128u);
            CHECK(s.frames_per_packet() == 5u);

            size_t off = 0;
            while (off < total_samples) {
                const size_t chunk = (total_samples - off) < 73u ? (total_samples - off) : 73u;
                CHECK(s.write(tone_pcm.data() + off * 2u, chunk));
                off += chunk;
            }
            CHECK(s.finish());

            const uint64_t expected_frames = (total_samples + 127u) / 128u;
            CHECK(v.total_frames == expected_frames);
            CHECK(s.stats().frames_encoded == expected_frames);
            CHECK(s.stats().packets_emitted == v.packet_count);
            CHECK(s.stats().payload_bytes == expected_frames * 119u);
        }
        const auto elapsed = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - t0).count();
        CHECK(elapsed < static_cast<double>(total_samples) / static_cast<double>(rate));

        {
            sbc::SbcStream s;
            sbc::StreamConfig cfg;
            cfg.sample_rate = rate;
            CHECK(s.open(cfg, [&](const uint8_t* p, size_t n) {
                silence_bytes.insert(silence_bytes.end(), p, p + n);
                return true;
            }));
            CHECK(s.write(silence_pcm.data(), total_samples));
            CHECK(s.finish());
        }
        CHECK(!tone_bytes.empty() && tone_bytes != silence_bytes);
    }

    // Stereo mode, lower bitpool (35 -> 82 bytes/frame), and callback failure handling.
    {
        sbc::SbcStream s;
        sbc::StreamConfig cfg;
        cfg.sample_rate = 48000;
        cfg.channel_mode = sbc::ChannelMode::Stereo;
        cfg.bitpool = 35;
        cfg.mtu = 679;

        uint32_t calls = 0;
        CHECK(s.open(cfg, [&](const uint8_t*, size_t) {
            ++calls;
            return calls < 2u;
        }));
        CHECK(s.frame_length() == 82u);
        const auto pcm = make_sine_s16(48000, 4800);
        CHECK(!s.write(pcm.data(), pcm.size() / 2u));
        CHECK(s.has_failed());
        CHECK(calls == 2u);
        CHECK(!s.write(pcm.data(), 128));
        CHECK(!s.finish());
        CHECK(calls == 2u);
    }
}

} // namespace

int main() {
    test_ldac_validation_and_lifecycle();
    test_ldac_reload_and_format_change();
    test_ldac_callback_failure_and_no_backlog();
    test_sbc_validation_and_singleton_guard();
    test_sbc_encoding_and_errors();
    std::printf("p1_stream_tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures != 0 ? 1 : 0;
}

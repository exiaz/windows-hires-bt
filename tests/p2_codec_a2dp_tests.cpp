#include "audio_pipeline.h"
#include "ldac_stream.h"
#include "sbc_stream.h"
#include "service_engine.h"

extern "C" {
#include "sim_sink.h"
}

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const char* expr, int line) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

constexpr double kPi = 3.14159265358979323846;

std::vector<float> make_sine_f32(uint32_t rate, size_t frames, double freq_l, double freq_r,
                                 float amp = 0.4f) {
    std::vector<float> out(frames * 2u);
    for (size_t i = 0; i < frames; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(rate);
        out[i * 2u] = amp * static_cast<float>(std::sin(2.0 * kPi * freq_l * t));
        out[i * 2u + 1u] = amp * static_cast<float>(std::sin(2.0 * kPi * freq_r * t + 0.5));
    }
    return out;
}

// Independent A2DP 1.4.1 section 12.9 SBC CRC-8 verifier (poly x^8+x^4+x^3+x^2+1 = 0x1D, init 0x0F).
uint8_t sbc_crc8_bits(const uint8_t* data, size_t bit_count) {
    uint8_t crc = 0x0Fu;
    for (size_t bit = 0; bit < bit_count; ++bit) {
        const uint8_t b = (data[bit >> 3] >> (7 - (bit & 7))) & 1u;
        const uint8_t fb = static_cast<uint8_t>(((crc >> 7) & 1u) ^ b);
        crc = static_cast<uint8_t>((crc << 1) ^ (fb ? 0x1Du : 0u));
    }
    return crc;
}

bool verify_sbc_frame(const uint8_t* frame, size_t len, uint32_t expected_rate,
                      sbc::ChannelMode expected_cm, uint8_t expected_blocks,
                      uint8_t expected_subbands, sbc::AllocationMethod expected_alloc,
                      uint8_t expected_bitpool) {
    if (len < 4u || frame[0] != 0x9Cu) return false;
    const uint8_t h = frame[1];
    const uint32_t rates[4] = {16000u, 32000u, 44100u, 48000u};
    const uint8_t blocks_tbl[4] = {4u, 8u, 12u, 16u};
    const uint32_t rate = rates[(h >> 6) & 3u];
    const uint8_t blocks = blocks_tbl[(h >> 4) & 3u];
    const uint8_t cm = (h >> 2) & 3u;
    const uint8_t alloc = (h >> 1) & 1u;
    const uint8_t subbands = (h & 1u) ? 8u : 4u;
    const uint8_t bitpool = frame[2];
    const uint8_t stored_crc = frame[3];

    uint8_t want_cm = 3u;
    if (expected_cm == sbc::ChannelMode::DualChannel) want_cm = 1u;
    else if (expected_cm == sbc::ChannelMode::Stereo) want_cm = 2u;
    const uint8_t want_alloc = (expected_alloc == sbc::AllocationMethod::Snr) ? 1u : 0u;

    if (rate != expected_rate || blocks != expected_blocks || cm != want_cm ||
        alloc != want_alloc || subbands != expected_subbands || bitpool != expected_bitpool) {
        return false;
    }

    const size_t expected_len =
        sbc::SbcStream::compute_frame_length(expected_cm, expected_blocks, expected_subbands, expected_bitpool);
    if (len != expected_len) return false;

    // Build bit stream for CRC-8: header byte 1, byte 2, optional join bits, and scale factors.
    std::vector<uint8_t> crc_input;
    crc_input.push_back(frame[1]);
    crc_input.push_back(frame[2]);
    const size_t extra_bits = (expected_cm == sbc::ChannelMode::JointStereo ? subbands : 0u) +
                              2u * static_cast<size_t>(subbands) * 4u;
    const size_t extra_bytes = (extra_bits + 7u) / 8u;
    if (4u + extra_bytes > len) return false;
    crc_input.insert(crc_input.end(), frame + 4u, frame + 4u + extra_bytes);
    const uint8_t calc_crc = sbc_crc8_bits(crc_input.data(), 16u + extra_bits);
    return calc_crc == stored_crc;
}

void test_ldac_formats_modes_and_abr() {
    // 1. All 4 PCM formats (S16LE, S24LE, S32LE, F32LE) across 48 kHz and 96 kHz + bitrate reporting.
    const ldac::SampleFormat formats[] = {
        ldac::SampleFormat::S16LE, ldac::SampleFormat::S24LE,
        ldac::SampleFormat::S32LE, ldac::SampleFormat::F32LE
    };
    const uint32_t rates[] = {44100u, 48000u, 88200u, 96000u};
    for (auto fmt : formats) {
        for (uint32_t rate : rates) {
            const size_t nframes = 2048u;
            const auto f32 = make_sine_f32(rate, nframes, 440.0, 880.0);
            std::vector<uint8_t> raw(nframes * ldac::LdacStream::bytes_per_stereo_frame(fmt));
            if (fmt == ldac::SampleFormat::F32LE) {
                std::memcpy(raw.data(), f32.data(), raw.size());
            } else if (fmt == ldac::SampleFormat::S16LE) {
                whbt::convert_f32_to_s16(f32.data(), nframes, reinterpret_cast<int16_t*>(raw.data()));
            } else if (fmt == ldac::SampleFormat::S24LE) {
                whbt::convert_f32_to_s24(f32.data(), nframes, raw.data());
            } else {
                whbt::convert_f32_to_s32(f32.data(), nframes, reinterpret_cast<int32_t*>(raw.data()));
            }

            ldac::LdacStream s;
            ldac::StreamConfig cfg{};
            cfg.sample_rate = rate;
            cfg.format = fmt;
            cfg.quality = ldac::Quality::Hq;
            cfg.mtu = 679u;
            uint32_t expected_ts = 0u;
            uint16_t expected_seq = 0u;
            const uint32_t spf = ldac::LdacStream::samples_per_frame(rate);
            size_t pkts = 0;

            CHECK(s.open(cfg, [&](const uint8_t* p, size_t n) {
                CHECK(n > 13u && n <= cfg.mtu);
                CHECK(p[0] == 0x80u && p[1] == 96u && p[13] == 0xAAu);
                const uint16_t seq = static_cast<uint16_t>((p[2] << 8) | p[3]);
                const uint32_t ts = (uint32_t(p[4]) << 24) | (uint32_t(p[5]) << 16) |
                                    (uint32_t(p[6]) << 8) | uint32_t(p[7]);
                CHECK(seq == expected_seq && ts == expected_ts);
                expected_seq = static_cast<uint16_t>(expected_seq + 1u);
                expected_ts += static_cast<uint32_t>(p[12]) * spf;
                ++pkts;
                return true;
            }));
            const int expected_hq_kbps = (rate == 44100u || rate == 88200u) ? 909 : 990;
            CHECK(s.active_bitrate_kbps() == expected_hq_kbps);
            CHECK(s.sample_format() == fmt);
            CHECK(s.write(raw.data(), nframes));
            CHECK(s.finish());
            CHECK(pkts >= 2u);
        }
    }

    // 2. DualChannel and Mono LDAC encoding + channel count validation.
    {
        ldac::LdacStream bad;
        ldac::StreamConfig cfg{};
        cfg.channel_mode = ldac::ChannelMode::Mono;
        cfg.channels = 2u;
        CHECK(!bad.open(cfg, [](const uint8_t*, size_t) { return true; }));
    }
    for (auto cm : {ldac::ChannelMode::DualChannel, ldac::ChannelMode::Mono}) {
        ldac::LdacStream s;
        ldac::StreamConfig cfg{};
        cfg.sample_rate = 48000u;
        cfg.channel_mode = cm;
        cfg.channels = (cm == ldac::ChannelMode::Mono) ? 1u : 2u;
        cfg.format = ldac::SampleFormat::F32LE;
        size_t pkts = 0;
        CHECK(s.open(cfg, [&](const uint8_t* p, size_t n) {
            CHECK(n > 13u && p[13] == 0xAAu);
            ++pkts;
            return true;
        }));
        std::vector<float> buf(1024u * cfg.channels, 0.1f);
        CHECK(s.write(buf.data(), 1024u));
        CHECK(s.finish());
        CHECK(pkts >= 2u);
    }

    // 3. LDAC ABR: SQ start climbs to HQ (990 kbps) when link is clean.
    {
        ldac::LdacStream s;
        ldac::StreamConfig cfg{};
        cfg.sample_rate = 48000u;
        cfg.format = ldac::SampleFormat::F32LE;
        cfg.quality = ldac::Quality::Sq;
        cfg.abr_max_quality = ldac::Quality::Hq;
        cfg.enable_abr = true;
        CHECK(s.open(cfg, [](const uint8_t*, size_t) { return true; }));
        CHECK(s.active_eqmid() == 1 && s.active_bitrate_kbps() == 660);

        const auto chunk = make_sine_f32(48000u, 960u, 440.0, 440.0); // 20 ms
        for (int tick = 0; tick < 250; ++tick) { // 5.0 s simulated clean link
            CHECK(s.write(chunk.data(), 960u));
            CHECK(s.abr_tick(0u));
        }
        CHECK(s.active_eqmid() == 0); // Climbed to LDACBT_EQMID_HQ
        CHECK(s.active_bitrate_kbps() == 990);
        CHECK(s.finish());
    }

    // 4. LDAC ABR ceiling cap: abr_max_quality = SQ prevents climbing to HQ.
    {
        ldac::LdacStream s;
        ldac::StreamConfig cfg{};
        cfg.sample_rate = 48000u;
        cfg.format = ldac::SampleFormat::F32LE;
        cfg.quality = ldac::Quality::Sq;
        cfg.abr_max_quality = ldac::Quality::Sq;
        cfg.enable_abr = true;
        CHECK(s.open(cfg, [](const uint8_t*, size_t) { return true; }));
        const auto chunk = make_sine_f32(48000u, 960u, 440.0, 440.0);
        for (int tick = 0; tick < 250; ++tick) {
            CHECK(s.write(chunk.data(), 960u));
            CHECK(s.abr_tick(0u));
        }
        CHECK(s.active_eqmid() == 1 && s.active_bitrate_kbps() == 660);
        CHECK(s.finish());
    }

    // 5. LDAC ABR custom LowLatency thresholds & invalid threshold rejection.
    {
        ldac::LdacStream bad;
        ldac::StreamConfig cfg{};
        cfg.enable_abr = true;
        cfg.abr_thresholds = {2u, 5u, 1u}; // Invalid: critical < dangerous
        CHECK(!bad.open(cfg, [](const uint8_t*, size_t) { return true; }));

        ldac::LdacStream ll;
        cfg.abr_thresholds = {4u, 3u, 1u};
        cfg.format = ldac::SampleFormat::F32LE;
        CHECK(ll.open(cfg, [](const uint8_t*, size_t) { return true; }));
        const auto chunk = make_sine_f32(48000u, 960u, 440.0, 440.0);
        CHECK(ll.write(chunk.data(), 960u));
        CHECK(ll.abr_tick(4u)); // Critical for LowLatency (4) -> drops immediately by 2 steps!
        CHECK(ll.write(chunk.data(), 960u));
        CHECK(ll.active_bitrate_kbps() < 660);
        CHECK(ll.finish());
    }
}

void test_sbc_full_a2dp_spec_and_crc8() {
    struct Case {
        uint32_t rate;
        sbc::ChannelMode cm;
        uint8_t blocks;
        uint8_t subbands;
        sbc::AllocationMethod alloc;
        uint8_t bitpool;
        size_t expected_frame_len;
        uint32_t expected_kbps;
    };
    const Case cases[] = {
        {44100u, sbc::ChannelMode::JointStereo, 16u, 8u, sbc::AllocationMethod::Loudness, 53u, 119u, 328u},
        {48000u, sbc::ChannelMode::JointStereo, 16u, 8u, sbc::AllocationMethod::Loudness, 53u, 119u, 357u},
        {44100u, sbc::ChannelMode::DualChannel, 16u, 8u, sbc::AllocationMethod::Loudness, 38u, 164u, 452u},
        {48000u, sbc::ChannelMode::DualChannel, 16u, 8u, sbc::AllocationMethod::Loudness, 38u, 164u, 492u},
        {48000u, sbc::ChannelMode::DualChannel, 16u, 8u, sbc::AllocationMethod::Loudness, 53u, 224u, 672u},
        {48000u, sbc::ChannelMode::Stereo,      12u, 8u, sbc::AllocationMethod::Snr,      35u,  65u, 260u},
        {48000u, sbc::ChannelMode::JointStereo,  8u, 4u, sbc::AllocationMethod::Snr,      18u,  27u, 324u},
        {44100u, sbc::ChannelMode::DualChannel,  4u, 8u, sbc::AllocationMethod::Snr,      24u,  36u, 397u},
    };

    for (const auto& c : cases) {
        CHECK(sbc::SbcStream::compute_frame_length(c.cm, c.blocks, c.subbands, c.bitpool) == c.expected_frame_len);
        CHECK(sbc::SbcStream::compute_bitrate_kbps(c.rate, c.cm, c.blocks, c.subbands, c.bitpool) == c.expected_kbps);

        const size_t nframes = 2048u;
        const auto f32 = make_sine_f32(c.rate, nframes, 523.25, 659.25);
        std::vector<int16_t> s16(nframes * 2u);
        whbt::convert_f32_to_s16(f32.data(), nframes, s16.data());

        sbc::SbcStream s;
        sbc::StreamConfig cfg{};
        cfg.sample_rate = c.rate;
        cfg.channel_mode = c.cm;
        cfg.blocks = c.blocks;
        cfg.subbands = c.subbands;
        cfg.allocation = c.alloc;
        cfg.bitpool = c.bitpool;
        cfg.mtu = 679u;

        size_t total_verified_frames = 0;
        CHECK(s.open(cfg, [&](const uint8_t* pkt, size_t len) {
            CHECK(len > 13u && len <= cfg.mtu);
            CHECK(pkt[0] == 0x80u && pkt[1] == 96u);
            const unsigned nf = pkt[12] & 0x0Fu;
            CHECK(nf >= 1u && nf <= 15u);
            CHECK(len == 13u + nf * c.expected_frame_len);
            for (unsigned i = 0; i < nf; ++i) {
                const uint8_t* f = pkt + 13u + i * c.expected_frame_len;
                CHECK(verify_sbc_frame(f, c.expected_frame_len, c.rate, c.cm,
                                       c.blocks, c.subbands, c.alloc, c.bitpool));
                ++total_verified_frames;
            }
            return true;
        }));
        CHECK(s.bitrate_kbps() == c.expected_kbps);
        CHECK(s.write(s16.data(), nframes));
        CHECK(s.finish());
        CHECK(total_verified_frames == (nframes + s.samples_per_frame() - 1u) / s.samples_per_frame());
    }

    // LowLatency SBC frame cap (max_frames_per_packet = 4 even when MTU 1024 could fit 8).
    {
        sbc::SbcStream s;
        sbc::StreamConfig cfg{};
        cfg.sample_rate = 48000u;
        cfg.channel_mode = sbc::ChannelMode::JointStereo;
        cfg.bitpool = 53u;
        cfg.mtu = 1024u;
        cfg.max_frames_per_packet = 4u;
        std::vector<uint16_t> seqs;
        std::vector<uint32_t> tss;
        CHECK(s.open(cfg, [&](const uint8_t* pkt, size_t len) {
            CHECK(len > 13u && (pkt[12] & 0x0Fu) <= 4u);
            seqs.push_back(static_cast<uint16_t>((pkt[2] << 8) | pkt[3]));
            tss.push_back((uint32_t(pkt[4]) << 24) | (uint32_t(pkt[5]) << 16) |
                          (uint32_t(pkt[6]) << 8) | uint32_t(pkt[7]));
            return true;
        }));
        CHECK(s.frames_per_packet() == 4u);
        const auto loud = make_sine_f32(48000u, 700u, 1000.0, 1000.0, 0.8f);
        std::vector<int16_t> loud16(700u * 2u);
        whbt::convert_f32_to_s16(loud.data(), 700u, loud16.data());
        CHECK(s.write(loud16.data(), 700u)); // Emits 1 packet (512 samples) + leaves 188 samples buffered.
        CHECK(seqs.size() == 1u);
        // reset_for_resume must discard the buffered 188 loud samples while preserving RTP seq/ts.
        CHECK(s.reset_for_resume());
        std::vector<int16_t> sil(512u * 2u, 0);
        CHECK(s.write(sil.data(), 512u)); // Emits exact 2nd packet from clean filterbank.
        CHECK(seqs.size() == 2u && seqs[0] == 0u && seqs[1] == 1u);
        CHECK(tss[0] == 0u && tss[1] == 512u);
        CHECK(s.finish());
    }

    // LDAC reset_for_resume preserves RTP seq/ts and discards partial/buffered PCM.
    {
        ldac::LdacStream s;
        ldac::StreamConfig cfg{};
        cfg.sample_rate = 48000u;
        cfg.format = ldac::SampleFormat::F32LE;
        cfg.quality = ldac::Quality::Sq;
        std::vector<uint16_t> seqs;
        std::vector<uint32_t> tss;
        std::vector<uint8_t> nframes_seen;
        CHECK(s.open(cfg, [&](const uint8_t* pkt, size_t) {
            seqs.push_back(static_cast<uint16_t>((pkt[2] << 8) | pkt[3]));
            tss.push_back((uint32_t(pkt[4]) << 24) | (uint32_t(pkt[5]) << 16) |
                          (uint32_t(pkt[6]) << 8) | uint32_t(pkt[7]));
            nframes_seen.push_back(pkt[12] & 0x0Fu);
            return true;
        }));
        const auto loud = make_sine_f32(48000u, 700u, 1000.0, 1000.0, 0.8f);
        CHECK(s.write(loud.data(), 700u));
        const size_t before = seqs.size();
        CHECK(before >= 1u);
        CHECK(s.reset_for_resume());
        const std::vector<float> sil(1024u * 2u, 0.0f);
        CHECK(s.write(sil.data(), 1024u));
        CHECK(s.finish());
        CHECK(seqs.size() > before);
        for (size_t i = 1; i < seqs.size(); ++i) {
            CHECK(static_cast<uint16_t>(seqs[i - 1] + 1u) == seqs[i]);
            CHECK(tss[i] == tss[i - 1] + static_cast<uint32_t>(nframes_seen[i - 1]) * 128u);
        }
    }
}

void test_audio_pipeline_converter_resampler_pacer() {
    // 1. PCM converters + NaN/Inf/overflow sanitization.
    {
        const float dirty[8] = {
            std::numeric_limits<float>::quiet_NaN(),
            std::numeric_limits<float>::infinity(),
            -std::numeric_limits<float>::infinity(),
            2.5f,
            -2.5f,
            0.5f,
            -0.5f,
            0.0f
        };
        float clean[8]{};
        whbt::convert_stereo_to_f32(dirty, whbt::PcmFormat::F32LE, 4u, clean);
        CHECK(clean[0] == 0.0f && clean[1] == 0.0f && clean[2] == 0.0f);
        CHECK(clean[3] == 1.0f && clean[4] == -1.0f);
        CHECK(std::fabs(clean[5] - 0.5f) < 1e-6f && std::fabs(clean[6] + 0.5f) < 1e-6f);

        int16_t s16[8]{};
        whbt::convert_f32_to_s16(dirty, 4u, s16);
        CHECK(s16[0] == 0 && s16[3] == 32767 && s16[4] == -32768 && s16[5] == 16384 && s16[6] == -16384);

        uint8_t s24[24]{};
        whbt::convert_f32_to_s24(clean, 4u, s24);
        float rt24[8]{};
        whbt::convert_stereo_to_f32(s24, whbt::PcmFormat::S24LE, 4u, rt24);
        CHECK(std::fabs(rt24[5] - 0.5f) < 1e-5f && std::fabs(rt24[6] + 0.5f) < 1e-5f);

        int32_t s32[8]{};
        whbt::convert_f32_to_s32(clean, 4u, s32);
        float rt32[8]{};
        whbt::convert_stereo_to_f32(s32, whbt::PcmFormat::S32LE, 4u, rt32);
        CHECK(std::fabs(rt32[5] - 0.5f) < 1e-6f && std::fabs(rt32[6] + 0.5f) < 1e-6f);
    }

    // 2. StereoResampler: bit-exact passthrough + windowed-sinc quality + reset isolation.
    {
        whbt::StereoResampler rs;
        CHECK(rs.configure(48000u, 48000u));
        CHECK(!rs.is_resampling());
        const auto in = make_sine_f32(48000u, 480u, 1000.0, 2000.0);
        std::vector<float> out;
        CHECK(rs.process(in.data(), 480u, out) == 480u);
        CHECK(out.size() == in.size());
        float max_err = 0.0f;
        for (size_t i = 0; i < in.size(); ++i) max_err = (std::max)(max_err, std::fabs(out[i] - in[i]));
        CHECK(max_err == 0.0f);
    }

    const std::pair<uint32_t, uint32_t> rate_pairs[] = {
        {48000u, 44100u}, {44100u, 48000u}, {48000u, 96000u}, {96000u, 48000u}, {44100u, 88200u}
    };
    for (auto [in_rate, out_rate] : rate_pairs) {
        whbt::StereoResampler rs;
        CHECK(rs.configure(in_rate, out_rate));
        CHECK(rs.is_resampling());

        // Stream 0.25 s in 10 ms chunks, check count ratio and stereo sine correlation.
        const size_t total_in = in_rate / 4u;
        const auto in = make_sine_f32(in_rate, total_in, 1000.0, 1500.0, 0.5f);
        std::vector<float> out;
        const size_t chunk = in_rate / 100u;
        for (size_t off = 0; off < total_in; off += chunk) {
            const size_t take = (std::min)(chunk, total_in - off);
            rs.process(in.data() + off * 2u, take, out);
        }
        const size_t out_frames = out.size() / 2u;
        const size_t expected_out = static_cast<size_t>(
            (static_cast<uint64_t>(total_in) * out_rate) / in_rate);
        const size_t diff = out_frames > expected_out ? (out_frames - expected_out) : (expected_out - out_frames);
        CHECK(diff <= 48u);

        // Verify steady-state sine correlation on both channels (skipping 64-frame startup latency).
        double dot_l = 0.0, n_out_l = 0.0, n_ref_l = 0.0;
        double dot_r = 0.0, n_out_r = 0.0, n_ref_r = 0.0;
        for (size_t i = 64u; i + 64u < out_frames; ++i) {
            const double t = static_cast<double>(i) / static_cast<double>(out_rate);
            const double ref_l = 0.5 * std::sin(2.0 * kPi * 1000.0 * t);
            const double ref_r = 0.5 * std::sin(2.0 * kPi * 1500.0 * t + 0.5);
            const double y_l = out[i * 2u];
            const double y_r = out[i * 2u + 1u];
            dot_l += y_l * ref_l; n_out_l += y_l * y_l; n_ref_l += ref_l * ref_l;
            dot_r += y_r * ref_r; n_out_r += y_r * y_r; n_ref_r += ref_r * ref_r;
        }
        const double corr_l = dot_l / std::sqrt(n_out_l * n_ref_l);
        const double corr_r = dot_r / std::sqrt(n_out_r * n_ref_r);
        CHECK(corr_l > 0.999 && corr_r > 0.999);

        // Reset must clear filter state completely (zero stale leakage into silence).
        rs.reset();
        std::vector<float> sil(200u * 2u, 0.0f);
        std::vector<float> sil_out;
        rs.process(sil.data(), 200u, sil_out);
        CHECK(whbt::is_silence_f32(sil_out.data(), sil_out.size() / 2u, 0.0f));
    }

    // 3. RealTimePacer: 1-hour drift test across all 4 A2DP rates + stall clamping.
    for (uint32_t rate : {44100u, 48000u, 88200u, 96000u}) {
        whbt::RealTimePacer pacer;
        whbt::RealTimePacer::Time now{};
        pacer.start(rate, now, 40u);
        const int steps_ms[] = {7, 11, 13, 5, 9};
        uint64_t total_ms = 0;
        size_t idx = 0;
        while (total_ms < 3600000ull) {
            const uint64_t step = (std::min)(
                static_cast<uint64_t>(steps_ms[idx++ % 5]), 3600000ull - total_ms);
            now += std::chrono::milliseconds(step);
            total_ms += step;
            const size_t due = pacer.due_frames(now);
            pacer.consume(due);
        }
        const uint64_t exact = static_cast<uint64_t>(rate) * 3600ull;
        const uint64_t drift = pacer.emitted_frames() > exact
            ? (pacer.emitted_frames() - exact) : (exact - pacer.emitted_frames());
        CHECK(drift <= 1ull && pacer.stall_clamps() == 0ull);

        // 500 ms OS scheduling stall must clamp cleanly to 40 ms burst.
        now += std::chrono::milliseconds(500);
        const size_t burst = pacer.due_frames(now);
        CHECK(burst == static_cast<size_t>((static_cast<uint64_t>(rate) * 40ull) / 1000ull));
        CHECK(pacer.stall_clamps() == 1ull);
        pacer.consume(burst);

        const auto next_t = pacer.next_due_time(128u);
        CHECK(next_t > now);
        CHECK(pacer.due_frames(next_t) >= 128u);
    }
}

struct Harness {
    whbt::OfflineDriver driver;
    whbt::OfflineServiceDriver adapter;
    a2dp::L2capLink::Time now{};
    whbt::ServiceEngine engine;
    sim_sink sink{};
    UINT16 next_sig_cid = 0x41;
    UINT16 next_media_cid = 0x51;
    size_t packets_delivered = 0;
    uint8_t last_sync_byte = 0;
    std::vector<whbt::Buffer> captured_rtp;
    bool fail_media_delivery = false;

    explicit Harness(const whbt::EngineConfig& cfg)
        : driver({42, 200, 0, 0, 0, 0, 0}),
          adapter(driver, 42),
          engine(cfg, [this] { return now; }) {
        sim_sink_init(&sink, [](void* ctx, const uint8_t* data, size_t size) {
            auto* self = static_cast<Harness*>(ctx);
            return self->driver.receive_signal(data, size) ? 0 : -1;
        }, this);
    }

    void pump(bool complete_media = true) {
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
                if (!fail_media_delivery) {
                    captured_rtp.push_back(rtp);
                    last_sync_byte = rtp[13];
                }
                if (driver.post(200, st.pending_token, !fail_media_delivery) && !fail_media_delivery) {
                    ++packets_delivered;
                }
            }
        }
    }

    void drive(int steps = 24, bool complete_media = true) {
        for (int i = 0; i < steps; ++i) {
            engine.step();
            pump(complete_media);
        }
    }
};

void test_a2dp_capabilities_delay_sbc_xq_and_live_quality() {
    // 1. Peer capabilities + AVDTP_DELAYREPORT + LDAC 96 kHz F32LE HQ + live quality switch.
    {
        whbt::EngineConfig cfg{};
        cfg.codec.allow_ldac = true;
        cfg.codec.ldac_pref_rate = 96000u;
        cfg.codec.ldac_quality = ldac::Quality::Hq;
        cfg.codec.ldac_sample_format = ldac::SampleFormat::F32LE;
        cfg.codec.enable_abr = false;
        cfg.enable_resampling = true;

        Harness h(cfg);
        h.sink.delay_report = 1;
        h.sink.delay_100us = 1750; // 175.0 ms sink latency
        CHECK(h.engine.attach(h.adapter, true));
        h.drive(32);

        const auto& snap = h.engine.snapshot();
        CHECK(snap.state == whbt::ConnectionState::Streaming);
        CHECK(snap.sample_rate == 96000u);
        CHECK(snap.peer_caps.discovered);
        CHECK(snap.peer_caps.supports_ldac && (snap.peer_caps.ldac_freq_mask & LDAC_FREQ_96000));
        CHECK(snap.peer_caps.supports_sbc && snap.peer_caps.sbc_max_bitpool == 53u);
        CHECK(snap.peer_caps.supports_aac); // Detected from JBL AAC SEP
        CHECK(snap.peer_caps.supports_delay_reporting && snap.peer_caps.delay_100us == 1750u);

        // Verify 96 kHz ring buffer scaling: HighQuality = 40 ms = 3840 frames, LowLatency = 20 ms = 1920 frames.
        CHECK(h.engine.pcm_ring().capacity() == 3840u);
        h.engine.set_profile(whbt::ListeningProfile::LowLatency);
        CHECK(h.engine.pcm_ring().capacity() == 1920u);

        const auto f32 = make_sine_f32(96000u, 1920u, 1000.0, 2000.0);
        CHECK(h.engine.push_pcm_ex(f32.data(), 1920u, 96000u, whbt::PcmFormat::F32LE) == 1920u);
        h.drive(24);
        CHECK(h.engine.snapshot().active_codec == A2DP_SEL_LDAC);
        CHECK(h.engine.snapshot().target_bitrate_kbps == 990u);
        CHECK(!h.engine.snapshot().resampling_active);

        // Live manual quality change HQ (990) -> MQ (330) without dropping stream or resetting RTP seq!
        // At 96 kHz, 1 MQ packet holds 6 frames * 256 samples = 1536 samples; feed 40 ms so transition + MQ flush.
        CHECK(h.engine.set_ldac_quality(ldac::Quality::Mq));
        CHECK(h.engine.push_pcm_ex(f32.data(), 1920u, 96000u, whbt::PcmFormat::F32LE) == 1920u);
        h.drive(24);
        CHECK(h.engine.push_pcm_ex(f32.data(), 1920u, 96000u, whbt::PcmFormat::F32LE) == 1920u);
        h.drive(24);
        CHECK(h.engine.snapshot().target_bitrate_kbps == 330u);
        CHECK(h.engine.snapshot().bitrate_change_count >= 1u);
        // Continuous monotonic RTP sequence across quality switch.
        CHECK(h.captured_rtp.size() >= 4u);
        for (size_t i = 1; i < h.captured_rtp.size(); ++i) {
            const uint16_t prev = static_cast<uint16_t>((h.captured_rtp[i - 1][2] << 8) | h.captured_rtp[i - 1][3]);
            const uint16_t curr = static_cast<uint16_t>((h.captured_rtp[i][2] << 8) | h.captured_rtp[i][3]);
            CHECK(static_cast<uint16_t>(prev + 1u) == curr);
        }
        whbt::CodecNotification notif{};
        CHECK(!h.engine.take_notification(notif)); // Quality switch emits 0 notifications.
    }

    // 2. Forced SBC Dual Channel (SBC-XQ 492 kbps @ 48 kHz, bitpool 38) + CRC-8 verification.
    {
        whbt::EngineConfig cfg{};
        cfg.codec.allow_ldac = false;
        cfg.codec.sbc_pref_rate = 48000u;
        cfg.codec.sbc_cm_mask = SBC_CM_DUAL;
        cfg.codec.sbc_max_bitpool = 38u;

        Harness h(cfg);
        CHECK(h.engine.attach(h.adapter, true));
        h.drive(32);
        const auto f32 = make_sine_f32(48000u, 1920u, 440.0, 880.0);
        CHECK(h.engine.push_pcm_ex(f32.data(), 1920u, 48000u, whbt::PcmFormat::F32LE) == 1920u);
        h.drive(24);
        const auto& snap = h.engine.snapshot();
        CHECK(snap.active_codec == A2DP_SEL_SBC);
        CHECK(snap.active_sbc_channel_mode == SBC_CM_DUAL);
        CHECK(snap.active_sbc_bitpool == 38u);
        CHECK(snap.target_bitrate_kbps == 492u);
        CHECK(!h.captured_rtp.empty());
        for (const auto& pkt : h.captured_rtp) {
            const unsigned nf = pkt[12] & 0x0Fu;
            CHECK(nf >= 1u && pkt.size() == 13u + nf * 164u);
            for (unsigned i = 0; i < nf; ++i) {
                CHECK(verify_sbc_frame(pkt.data() + 13u + i * 164u, 164u, 48000u,
                                       sbc::ChannelMode::DualChannel, 16u, 8u,
                                       sbc::AllocationMethod::Loudness, 38u));
            }
        }
    }
}

// Drives one 10 ms audio period and delivers `chunks` periods of loopback audio at once.
void play_period(Harness& h, const std::vector<float>& tone, int chunks = 1) {
    for (int i = 0; i < chunks; ++i)
        h.engine.push_pcm_ex(tone.data(), tone.size() / 2u, 48000u, whbt::PcmFormat::F32LE);
    h.now += std::chrono::milliseconds(10);
    h.drive(4);
}

void test_stream_start_and_headset_suspend() {
    auto cfg = whbt::EngineConfig::realtime_a2dp();
    cfg.idle_suspend_ms = 200u;
    Harness h(cfg);
    CHECK(h.engine.attach(h.adapter, true));
    h.drive(32);
    const auto tone = make_sine_f32(48000u, 480u, 440.0, 660.0, 0.35f);
    const std::vector<float> silence(480u * 2u, 0.0f);
    for (int i = 0; i < 20; ++i) play_period(h, tone);
    for (int i = 0; i < 30; ++i) play_period(h, silence);
    CHECK(h.engine.snapshot().idle_suspended);

    // The headset answers Start after 80 ms. Audio from that time must not become a gap or a full buffer.
    const auto overruns = h.engine.snapshot().pcm_overruns;
    for (int i = 0; i < 8; ++i) {
        h.engine.push_pcm_ex(tone.data(), 480u, 48000u, whbt::PcmFormat::F32LE);
        h.now += std::chrono::milliseconds(10);
        h.engine.step(); // The Start command stays in the driver. No answer yet.
    }
    CHECK(h.engine.link().session().state() == AVDTP_SRC_STARTING);
    CHECK(h.engine.pcm_ring().size() == h.engine.pcm_ring().capacity() / 4u); // Half of the 40 ms target.
    h.drive(4);
    CHECK(h.engine.link().session().state() == AVDTP_SRC_STREAMING);
    for (int i = 0; i < 20; ++i) play_period(h, tone);
    CHECK(h.engine.snapshot().pcm_overruns == overruns);
    CHECK(h.engine.snapshot().pcm_underruns == 0u);

    // A source clock 1 % faster than the PC clock must not drop audio.
    const auto fast = make_sine_f32(48000u, 485u, 440.0, 660.0, 0.35f);
    for (int i = 0; i < 1000; ++i) play_period(h, fast);
    CHECK(h.engine.snapshot().pcm_overruns == overruns);

    // This thread wakes 40 ms late and gets all the audio at once. Latency must not grow.
    for (int i = 0; i < 20; ++i) {
        h.now += std::chrono::milliseconds(30);
        play_period(h, tone, 4);
    }
    CHECK(h.engine.snapshot().pcm_overruns == overruns);
    CHECK(h.engine.pcm_ring().size() <= h.engine.pcm_ring().capacity() / 2u);

    // One short gap is one underrun. A long pause is not an underrun.
    for (int i = 0; i < 10; ++i) { h.now += std::chrono::milliseconds(10); h.drive(4); }
    for (int i = 0; i < 5; ++i) play_period(h, tone);
    CHECK(h.engine.snapshot().pcm_underruns == 1u);

    // The headset suspends the stream itself (for example, for a call). Audio must come back.
    const uint8_t suspend[] = {0x50, 0x09, static_cast<uint8_t>(h.engine.link().session().config().codec == A2DP_SEL_LDAC
                                                                    ? AVDTP_SRC_SEID_LDAC << 2 : AVDTP_SRC_SEID_SBC << 2)};
    CHECK(h.driver.receive_signal(suspend, sizeof(suspend)));
    h.drive(4);
    CHECK(h.engine.link().session().state() == AVDTP_SRC_OPEN);
    CHECK(h.engine.snapshot().state == whbt::ConnectionState::ConnectedIdle);
    play_period(h, tone);
    CHECK(h.engine.link().session().state() == AVDTP_SRC_OPEN); // No immediate fight with the headset.
    for (int i = 0; i < 110; ++i) play_period(h, tone);
    CHECK(h.engine.link().session().state() == AVDTP_SRC_STREAMING);
}

void test_realtime_a2dp_engine_resampling_idle_renegotiation_and_fallback() {
    // 1. Real-time paced WASAPI F32LE 44.1 kHz -> 48 kHz LDAC ABR (SQ -> HQ climb),
    //    idle auto-suspend + instant zero-warmup wake, and live LDAC -> SBC-XQ renegotiation.
    {
        auto cfg = whbt::EngineConfig::realtime_a2dp();
        cfg.idle_suspend_ms = 200u; // Short for fast deterministic test.
        Harness h(cfg);
        CHECK(h.engine.attach(h.adapter, true));
        h.drive(32);
        CHECK(h.engine.snapshot().state == whbt::ConnectionState::Streaming);
        CHECK(h.engine.snapshot().sample_rate == 48000u);

        // Stream 4.5 seconds of 44.1 kHz F32LE in 10 ms bursts -> must resample and climb SQ (660) -> HQ (990)!
        const auto chunk44 = make_sine_f32(44100u, 441u, 440.0, 660.0, 0.35f);
        uint32_t peak_kbps = 0;
        for (int ms = 0; ms < 4500; ms += 10) {
            h.engine.push_pcm_ex(chunk44.data(), 441u, 44100u, whbt::PcmFormat::F32LE);
            h.now += std::chrono::milliseconds(10);
            h.drive(4);
            peak_kbps = (std::max)(peak_kbps, h.engine.snapshot().target_bitrate_kbps);
        }
        CHECK(h.engine.snapshot().active_codec == A2DP_SEL_LDAC);
        CHECK(h.engine.snapshot().resampling_active);
        CHECK(h.engine.snapshot().source_sample_rate == 44100u);
        CHECK(peak_kbps == 990u);
        CHECK(h.engine.snapshot().bitrate_change_count >= 1u);
        whbt::CodecNotification notif{};
        CHECK(!h.engine.take_notification(notif)); // ABR climb must emit 0 notifications!

        // Switch source input to native 48 kHz -> resampling disables automatically!
        const auto chunk48 = make_sine_f32(48000u, 480u, 440.0, 660.0, 0.35f);
        h.engine.push_pcm_ex(chunk48.data(), 480u, 48000u, whbt::PcmFormat::F32LE);
        h.now += std::chrono::milliseconds(10);
        h.drive(4);
        CHECK(!h.engine.snapshot().resampling_active);

        // Feed >200 ms of silence -> idle auto-suspend kicks in cleanly.
        const std::vector<float> sil48(480u * 2u, 0.0f);
        for (int i = 0; i < 30; ++i) {
            h.engine.push_pcm_ex(sil48.data(), 480u, 48000u, whbt::PcmFormat::F32LE);
            h.now += std::chrono::milliseconds(10);
            h.drive(4);
        }
        CHECK(h.engine.snapshot().idle_suspended);
        CHECK(h.engine.snapshot().state == whbt::ConnectionState::ConnectedIdle);
        CHECK(h.engine.link().session().state() == AVDTP_SRC_OPEN);

        // Non-silent audio wakes stream immediately without 300 ms mute!
        const size_t before_wake = h.packets_delivered;
        CHECK(h.engine.push_pcm_ex(chunk48.data(), 480u, 48000u, whbt::PcmFormat::F32LE) > 0u);
        h.drive(12);
        CHECK(!h.engine.snapshot().idle_suspended);
        CHECK(h.engine.snapshot().state == whbt::ConnectionState::Streaming);
        h.now += std::chrono::milliseconds(20);
        h.engine.push_pcm_ex(chunk48.data(), 480u, 48000u, whbt::PcmFormat::F32LE);
        h.drive(8);
        CHECK(h.packets_delivered > before_wake);

        // Live in-session renegotiation: switch LDAC -> SBC Dual Channel XQ on the same signaling link!
        auto sbc_prefs = cfg.codec;
        sbc_prefs.allow_ldac = false;
        sbc_prefs.sbc_cm_mask = SBC_CM_DUAL;
        sbc_prefs.sbc_max_bitpool = 38u;
        h.engine.set_codec_preferences(sbc_prefs, true);
        h.drive(48);
        CHECK(h.engine.snapshot().state == whbt::ConnectionState::Streaming);
        // SBC Dual Channel bitpool 38 packs 4 frames/packet = 512 stereo samples before first RTP packet.
        for (int i = 0; i < 3; ++i) {
            CHECK(h.engine.push_pcm_ex(chunk48.data(), 480u, 48000u, whbt::PcmFormat::F32LE) == 480u);
            h.now += std::chrono::milliseconds(10);
            h.drive(12);
        }
        CHECK(h.engine.snapshot().active_codec == A2DP_SEL_SBC);
        CHECK(h.engine.snapshot().target_bitrate_kbps == 492u);
        CHECK(h.engine.take_notification(notif));
        CHECK(notif.previous_codec == A2DP_SEL_LDAC && notif.new_codec == A2DP_SEL_SBC);
        CHECK(!h.engine.take_notification(notif));
    }

    // 2. Persistent link failure on LDAC -> auto retry once -> auto fallback to SBC with 1 notification.
    {
        auto cfg = whbt::EngineConfig::realtime_a2dp();
        cfg.enable_realtime_pacing = false; // Instant stepping for failure test.
        cfg.idle_suspend_ms = 0u;
        cfg.fallback_abort_threshold = 2u;

        Harness h(cfg);
        CHECK(h.engine.attach(h.adapter, true));
        h.drive(32);

        const auto chunk48 = make_sine_f32(48000u, 960u, 440.0, 440.0, 0.4f);
        CHECK(h.engine.push_pcm_ex(chunk48.data(), 960u, 48000u, whbt::PcmFormat::F32LE) == 960u);
        h.drive(16);
        CHECK(h.engine.snapshot().active_codec == A2DP_SEL_LDAC);

        // Failure #1: triggers LDAC abort and automatic LDAC retry (still LDAC).
        h.fail_media_delivery = true;
        CHECK(h.engine.push_pcm_ex(chunk48.data(), 960u, 48000u, whbt::PcmFormat::F32LE) == 960u);
        h.drive(6);
        h.fail_media_delivery = false;
        h.drive(48);
        CHECK(h.engine.snapshot().state == whbt::ConnectionState::Streaming);
        CHECK(h.engine.link().session().config().codec == A2DP_SEL_LDAC);

        // Failure #2 (consecutive without 16 healthy packets): automatically falls back to SBC!
        h.fail_media_delivery = true;
        CHECK(h.engine.push_pcm_ex(chunk48.data(), 960u, 48000u, whbt::PcmFormat::F32LE) == 960u);
        h.drive(6);
        h.fail_media_delivery = false;
        h.drive(48);
        CHECK(h.engine.snapshot().state == whbt::ConnectionState::Streaming);
        CHECK(h.engine.link().session().config().codec == A2DP_SEL_SBC);

        CHECK(h.engine.push_pcm_ex(chunk48.data(), 960u, 48000u, whbt::PcmFormat::F32LE) == 960u);
        h.drive(16);
        CHECK(h.engine.snapshot().active_codec == A2DP_SEL_SBC);
        CHECK(!h.engine.snapshot().fallback_reason.empty());

        whbt::CodecNotification notif{};
        CHECK(h.engine.take_notification(notif));
        CHECK(notif.previous_codec == A2DP_SEL_LDAC && notif.new_codec == A2DP_SEL_SBC);
        CHECK(!notif.reason.empty());
        CHECK(!h.engine.take_notification(notif)); // Strictly 1 notification!
    }
}

} // namespace

int main() {
    test_ldac_formats_modes_and_abr();
    test_sbc_full_a2dp_spec_and_crc8();
    test_audio_pipeline_converter_resampler_pacer();
    test_a2dp_capabilities_delay_sbc_xq_and_live_quality();
    test_realtime_a2dp_engine_resampling_idle_renegotiation_and_fallback();
    test_stream_start_and_headset_suspend();
    std::printf("p2_codec_a2dp_tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures != 0 ? 1 : 0;
}

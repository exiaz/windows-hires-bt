#include "audio_capture.h"
#include "service_host.h"
#include "service_ipc.h"

#include <windows.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <string>
#include <thread>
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

std::wstring temp_wav_path(const wchar_t* tag) {
    wchar_t dir[MAX_PATH]{};
    GetTempPathW(MAX_PATH, dir);
    return std::wstring(dir) + L"whbt_wav_" + std::to_wstring(GetCurrentProcessId()) + L"_" + tag + L".wav";
}

std::wstring unique_pipe(const wchar_t* tag) {
    return L"\\\\.\\pipe\\WhbtAudioTest_" + std::to_wstring(GetCurrentProcessId()) + L"_" + tag;
}

bool write_wav_file(const std::wstring& path, uint16_t tag, uint16_t channels,
                    uint32_t rate, uint16_t bits, const std::vector<uint8_t>& pcm_data) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) return false;

    const uint32_t data_sz = static_cast<uint32_t>(pcm_data.size());
    const uint32_t riff_sz = 36u + data_sz;
    const uint16_t block_align = static_cast<uint16_t>(channels * (bits / 8u));
    const uint32_t byte_rate = rate * block_align;

    auto wr16 = [&](uint16_t v) {
        uint8_t b[2] = {static_cast<uint8_t>(v & 0xFFu), static_cast<uint8_t>((v >> 8) & 0xFFu)};
        out.write(reinterpret_cast<const char*>(b), 2);
    };
    auto wr32 = [&](uint32_t v) {
        uint8_t b[4] = {
            static_cast<uint8_t>(v & 0xFFu), static_cast<uint8_t>((v >> 8) & 0xFFu),
            static_cast<uint8_t>((v >> 16) & 0xFFu), static_cast<uint8_t>((v >> 24) & 0xFFu)
        };
        out.write(reinterpret_cast<const char*>(b), 4);
    };

    out.write("RIFF", 4);
    wr32(riff_sz);
    out.write("WAVE", 4);
    out.write("fmt ", 4);
    wr32(16u);
    wr16(tag);
    wr16(channels);
    wr32(rate);
    wr32(byte_rate);
    wr16(block_align);
    wr16(bits);
    out.write("data", 4);
    wr32(data_sz);
    out.write(reinterpret_cast<const char*>(pcm_data.data()), static_cast<std::streamsize>(pcm_data.size()));
    return static_cast<bool>(out);
}

void test_endpoint_classification() {
    bool bt = false, hfp = false;
    whbt::classify_endpoint_name("Headset (WH950NB Hands-Free AG Audio)", bt, hfp);
    CHECK(bt && hfp);

    whbt::classify_endpoint_name("Headphones (EDIFIER WH950NB Stereo)", bt, hfp);
    CHECK(bt && !hfp);

    whbt::classify_endpoint_name("Headphones (Galaxy Buds3 FE Stereo)", bt, hfp);
    CHECK(bt && !hfp);

    whbt::classify_endpoint_name("Speakers (Realtek(R) Audio)", bt, hfp);
    CHECK(!bt && !hfp);

    whbt::classify_endpoint_name("Bluetooth HFP Audio", bt, hfp);
    CHECK(bt && hfp);

    // The enumerator decides when the name says nothing about Bluetooth.
    whbt::classify_endpoint_name("Headphones (Buds3 FE)", bt, hfp, "BTHENUM");
    CHECK(bt && !hfp);
    whbt::classify_endpoint_name("Kopfh\xC3\xB6rer (Buds3 FE)", bt, hfp, "BTHHFENUM");
    CHECK(bt && hfp);
    whbt::classify_endpoint_name("Speakers (USB Audio)", bt, hfp, "USB");
    CHECK(!bt && !hfp);
}

void test_stereo_normalization() {
    // 1. Mono S16LE -> duplicated stereo float32.
    {
        const int16_t mono[2] = {16384, -16384};
        std::vector<float> out;
        whbt::normalize_to_stereo_f32(
            reinterpret_cast<const uint8_t*>(mono), 2u, 1u, 16u, false, false, out);
        CHECK(out.size() == 4u);
        CHECK(std::fabs(out[0] - 0.5f) < 1e-5f && std::fabs(out[1] - 0.5f) < 1e-5f);
        CHECK(std::fabs(out[2] + 0.5f) < 1e-5f && std::fabs(out[3] + 0.5f) < 1e-5f);
    }

    // 2. Stereo packed S24LE.
    {
        const float src[2] = {0.25f, -0.75f};
        uint8_t s24[6]{};
        whbt::convert_f32_to_s24(src, 1u, s24);
        std::vector<float> out;
        whbt::normalize_to_stereo_f32(s24, 1u, 2u, 24u, false, false, out);
        CHECK(out.size() == 2u);
        CHECK(std::fabs(out[0] - 0.25f) < 1e-5f && std::fabs(out[1] + 0.75f) < 1e-5f);
    }

    // 3. 5.1 (6-ch) F32LE with NaN / overflow -> takes sanitized FL/FR.
    {
        const float mc[12] = {
            std::numeric_limits<float>::quiet_NaN(), 2.5f, 0.1f, 0.2f, 0.3f, 0.4f,
            -3.0f, std::numeric_limits<float>::infinity(), 0.5f, 0.6f, 0.7f, 0.8f
        };
        std::vector<float> out;
        whbt::normalize_to_stereo_f32(
            reinterpret_cast<const uint8_t*>(mc), 2u, 6u, 32u, true, false, out);
        CHECK(out.size() == 4u);
        CHECK(out[0] == 0.0f && out[1] == 1.0f && out[2] == -1.0f && out[3] == 0.0f);
    }

    // 4. Silent buffer flag ignores non-zero bytes.
    {
        const float loud[4] = {0.9f, -0.9f, 0.8f, -0.8f};
        std::vector<float> out;
        whbt::normalize_to_stereo_f32(
            reinterpret_cast<const uint8_t*>(loud), 2u, 2u, 32u, true, true, out);
        CHECK(out.size() == 4u && whbt::is_silence_f32(out.data(), 2u, 0.0f));
    }
}

void test_wav_source_and_service_host_integration() {
    // 1. 44.1 kHz 16-bit Stereo WAV -> ServiceHost (resamples 44.1 -> 48 kHz LDAC over IPC).
    const std::wstring wav44 = temp_wav_path(L"44k_s16");
    {
        const size_t nframes = 4410u; // 100 ms
        std::vector<uint8_t> raw(nframes * 4u);
        auto* s16 = reinterpret_cast<int16_t*>(raw.data());
        for (size_t i = 0; i < nframes; ++i) {
            const double t = static_cast<double>(i) / 44100.0;
            s16[i * 2u] = static_cast<int16_t>(12000.0 * std::sin(2.0 * kPi * 440.0 * t));
            s16[i * 2u + 1u] = static_cast<int16_t>(12000.0 * std::sin(2.0 * kPi * 880.0 * t));
        }
        CHECK(write_wav_file(wav44, 1u, 2u, 44100u, 16u, raw));
    }

    // Direct WavFileAudioSource non-looping EOF check.
    {
        whbt::WavFileAudioSource src(wav44, false, false);
        std::string err;
        CHECK(src.open(err) && src.is_open() && src.sample_rate() == 44100u);
        size_t total = 0;
        for (int i = 0; i < 64; ++i) {
            std::vector<float> buf;
            if (!src.read_frames(buf, 10u)) break;
            total += buf.size() / 2u;
        }
        CHECK(total == 4410u);
        src.close();
    }

    // 96 kHz 32-bit float Mono WAV -> upmixed to stereo cleanly.
    const std::wstring wav96 = temp_wav_path(L"96k_f32_mono");
    {
        const size_t nframes = 1024u;
        std::vector<uint8_t> raw(nframes * 4u);
        auto* f32 = reinterpret_cast<float*>(raw.data());
        for (size_t i = 0; i < nframes; ++i) f32[i] = 0.5f;
        CHECK(write_wav_file(wav96, 3u, 1u, 96000u, 32u, raw));

        whbt::WavFileAudioSource src(wav96, false, false);
        std::string err;
        CHECK(src.open(err) && src.sample_rate() == 96000u);
        std::vector<float> buf;
        CHECK(src.read_frames(buf, 10u));
        CHECK(buf.size() >= 200u);
        CHECK(std::fabs(buf[0] - 0.5f) < 1e-6f && std::fabs(buf[1] - 0.5f) < 1e-6f);
        src.close();
        (void)DeleteFileW(wav96.c_str());
    }

    // Feed looping 44.1 kHz WAV through ServiceHost -> LDAC 48 kHz + resampling flag over IPC.
    {
        const std::wstring pipe = unique_pipe(L"wav_host");
        whbt::ServiceHost host;
        whbt::ServiceHostOptions opts{};
        opts.pipe_name = pipe;
        opts.persist_prefs = false;
        opts.simulated = true;
        opts.start_ipc = true;
        opts.start_background_loop = true;
        opts.realtime_pacing = false;
        opts.sim_tick_ms = 5u;
        opts.audio_mode = whbt::AudioFeedMode::WavFile;
        opts.wav_path = wav44;
        opts.wav_loop = true;

        std::string err;
        CHECK(host.start(opts, err));

        whbt::ServiceIpcClient client(pipe);
        whbt::IpcStatus st = whbt::IpcStatus::Failed;
        whbt::IpcStatusResp resp{};
        bool ready = false;
        for (int i = 0; i < 150; ++i) {
            if (client.get_status(resp, st) &&
                resp.active_codec == A2DP_SEL_LDAC &&
                resp.source_sample_rate == 44100u &&
                (resp.flags & 2u) != 0u) {
                ready = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        CHECK(ready);
        CHECK(resp.sample_rate == 48000u);
        CHECK((resp.flags & 128u) != 0u); // audio_feed_active
        CHECK((resp.flags & 64u) == 0u);  // not HFP
        CHECK(whbt::read_fixed_str(resp.monitored_endpoint, sizeof(resp.monitored_endpoint)) == "WAV File Feed");
        host.stop();
    }

    (void)DeleteFileW(wav44.c_str());
}

class MockHfpSource final : public whbt::AudioFeedSource {
public:
    bool open(std::string&) override { open_ = ++attempts > failures; return open_; }
    int failures = 0;
    int attempts = 0;
    void close() override { open_ = false; }
    bool is_open() const noexcept override { return open_; }
    uint32_t sample_rate() const noexcept override { return 48000u; }
    std::string description() const override { return "Mock HFP"; }
    std::string endpoint_name() const override { return "Headset (WH950NB Hands-Free AG Audio)"; }
    bool is_hfp_active() const noexcept override { return true; }
    bool read_frames(std::vector<float>& out, uint32_t) override {
        out.resize(out.size() + 480u * 2u, 0.1f);
        return true;
    }
    void flush() override {}

private:
    bool open_ = false;
};

void test_deferred_capture_retry() {
    whbt::ServiceHost host;
    whbt::ServiceHostOptions opts{};
    auto now = a2dp::L2capLink::Time{};
    opts.clock = [&] { return now; };
    opts.start_background_loop = opts.start_ipc = opts.persist_prefs = false;
    opts.simulated = opts.allow_deferred_audio = true;
    opts.audio_mode = whbt::AudioFeedMode::WasapiLoopback;
    MockHfpSource* source = nullptr;
    opts.audio_source_factory = [&] {
        auto mock = std::make_unique<MockHfpSource>();
        source = mock.get();
        mock->failures = 1;
        return mock;
    };
    std::string err;
    CHECK(host.start(opts, err));
    host.step_once();
    host.step_once();
    CHECK(source && source->attempts == 1 && !source->is_open());
    now += std::chrono::seconds(2);
    host.step_once();
    CHECK(source && source->attempts == 2 && source->is_open());
}

void test_hfp_telemetry_over_ipc() {
    const std::wstring pipe = unique_pipe(L"hfp");
    whbt::ServiceHost host;
    whbt::ServiceHostOptions opts{};
    opts.pipe_name = pipe;
    opts.persist_prefs = false;
    opts.simulated = true;
    opts.start_ipc = true;
    opts.start_background_loop = true;
    opts.realtime_pacing = false;
    opts.sim_tick_ms = 5u;
    opts.audio_source_factory = [] { return std::make_unique<MockHfpSource>(); };

    std::string err;
    CHECK(host.start(opts, err));

    whbt::ServiceIpcClient client(pipe);
    whbt::IpcStatus st = whbt::IpcStatus::Failed;
    whbt::IpcStatusResp resp{};
    CHECK(client.get_status(resp, st));
    CHECK((resp.flags & 64u) != 0u);  // hfp_active
    CHECK((resp.flags & 128u) != 0u); // audio_feed_active
    CHECK(whbt::read_fixed_str(resp.monitored_endpoint, sizeof(resp.monitored_endpoint)) ==
          "Headset (WH950NB Hands-Free AG Audio)");
    host.stop();
}

void test_wasapi_readonly_endpoints_and_loopback_smoke() {
    {
        whbt::MmcssProAudioGuard mmcss;
        CHECK(mmcss.active());
    }

    std::vector<whbt::AudioEndpointInfo> eps;
    std::string err;
    CHECK(whbt::enumerate_render_endpoints_readonly(eps, err));

    std::string default_id;
    for (const auto& e : eps) {
        CHECK(!e.id.empty() && !e.friendly_name.empty());
        if (e.is_default_console) default_id = e.id;
    }

    if (!default_id.empty()) {
        // Loopback duplication guard must reject capturing the excluded self endpoint.
        whbt::WasapiLoopbackSource guarded("", default_id);
        std::string guard_err;
        CHECK(!guarded.open(guard_err));
        CHECK(!guarded.is_open());

        // Read-only live WASAPI loopback open/read/flush/close (never plays audio or changes volume).
        whbt::WasapiLoopbackSource live;
        std::string open_err;
        CHECK(live.open(open_err));
        CHECK(live.is_open() && live.sample_rate() >= 8000u);
        CHECK(!live.endpoint_name().empty());
        std::vector<float> buf;
        CHECK(live.read_frames(buf, 20u));
        live.flush();
        live.close();
        CHECK(!live.is_open());
    }
}

} // namespace

int main() {
    test_endpoint_classification();
    test_stereo_normalization();
    test_wav_source_and_service_host_integration();
    test_hfp_telemetry_over_ipc();
    test_deferred_capture_retry();
    test_wasapi_readonly_endpoints_and_loopback_smoke();
    std::printf("p3_audio_capture_tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures != 0 ? 1 : 0;
}

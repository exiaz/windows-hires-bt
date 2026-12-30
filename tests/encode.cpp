#if defined(__has_include)
#if __has_include("ldac_stream.h")
#include "ldac_stream.h"
#else
#include "../src/ldac_stream.h"
#endif
#else
#include "ldac_stream.h"
#endif

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "audio_pipeline.h"

extern "C" {
#include "wav.h"
}

namespace {

enum class CliMode {
    Sq,
    Mq,
    Hq,
    Switch,
    Abr,
};

struct CliOptions {
    std::string input_path;
    std::string packets_path;
    CliMode mode = CliMode::Sq;
    size_t mtu = ldac::kMinMtu;
    bool use_f32 = false;
    uint32_t resample_rate = 0;
};

class WavReader {
public:
    WavReader() noexcept = default;

    ~WavReader() {
        close();
    }

    WavReader(const WavReader&) = delete;
    WavReader& operator=(const WavReader&) = delete;

    bool open(const char* path) {
        close();
        if (wav_open(&wav_, path) != 0) {
            return false;
        }
        opened_ = true;
        return true;
    }

    void close() noexcept {
        if (opened_) {
            wav_close(&wav_);
            opened_ = false;
        }
    }

    size_t read(void* buf, size_t stereo_frames) {
        return wav_read(&wav_, buf, stereo_frames);
    }

    const wav_file& info() const noexcept {
        return wav_;
    }

private:
    wav_file wav_{};
    bool opened_ = false;
};

bool parse_mode(const char* text, CliMode& out) {
    if (std::strcmp(text, "sq") == 0) {
        out = CliMode::Sq;
        return true;
    }
    if (std::strcmp(text, "mq") == 0) {
        out = CliMode::Mq;
        return true;
    }
    if (std::strcmp(text, "hq") == 0) {
        out = CliMode::Hq;
        return true;
    }
    if (std::strcmp(text, "switch") == 0) {
        out = CliMode::Switch;
        return true;
    }
    if (std::strcmp(text, "abr") == 0) {
        out = CliMode::Abr;
        return true;
    }
    return false;
}

bool parse_mtu(const char* text, size_t& out) {
    if (text == nullptr || text[0] == '\0' || text[0] == '-') {
        return false;
    }
    errno = 0;
    char* end = nullptr;
    const unsigned long long parsed = std::strtoull(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || parsed > 65535ull) {
        return false;
    }
    out = static_cast<size_t>(parsed);
    return true;
}

void print_usage() {
    std::fprintf(
        stderr,
        "Usage: encode <input.wav> [--quality sq|mq|hq|switch|abr] [--mtu N] [--packets out.bin]\n");
}

bool parse_args(int argc, char** argv, CliOptions& opts) {
    bool has_quality = false;
    bool has_mtu = false;
    bool has_packets = false;

    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        if (std::strcmp(arg, "--quality") == 0) {
            if (has_quality || i + 1 >= argc) {
                std::fprintf(stderr, "Error: invalid or missing --quality argument\n");
                return false;
            }
            if (!parse_mode(argv[++i], opts.mode)) {
                std::fprintf(stderr, "Error: unsupported --quality value '%s'\n", argv[i]);
                return false;
            }
            has_quality = true;
        } else if (std::strcmp(arg, "--mtu") == 0) {
            if (has_mtu || i + 1 >= argc) {
                std::fprintf(stderr, "Error: invalid or missing --mtu argument\n");
                return false;
            }
            if (!parse_mtu(argv[++i], opts.mtu)) {
                std::fprintf(stderr, "Error: invalid MTU value '%s'\n", argv[i]);
                return false;
            }
            has_mtu = true;
        } else if (std::strcmp(arg, "--packets") == 0) {
            if (has_packets || i + 1 >= argc) {
                std::fprintf(stderr, "Error: invalid or missing --packets argument\n");
                return false;
            }
            opts.packets_path = argv[++i];
            if (opts.packets_path.empty()) {
                std::fprintf(stderr, "Error: --packets path must not be empty\n");
                return false;
            }
            has_packets = true;
        } else if (std::strcmp(arg, "--f32") == 0) {
            opts.use_f32 = true;
        } else if (std::strcmp(arg, "--resample") == 0) {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "Error: missing --resample value\n");
                return false;
            }
            char* end = nullptr;
            errno = 0;
            const unsigned long long parsed = std::strtoull(argv[++i], &end, 10);
            if (errno != 0 || end == argv[i] || *end != '\0' || parsed > 192000ull ||
                !ldac::LdacStream::is_valid_sample_rate(static_cast<uint32_t>(parsed))) {
                std::fprintf(stderr, "Error: invalid --resample rate\n");
                return false;
            }
            opts.resample_rate = static_cast<uint32_t>(parsed);
        } else if (arg[0] == '-') {
            std::fprintf(stderr, "Error: unknown option '%s'\n", arg);
            return false;
        } else {
            if (!opts.input_path.empty()) {
                std::fprintf(stderr, "Error: unexpected extra positional argument '%s'\n", arg);
                return false;
            }
            opts.input_path = arg;
        }
    }

    if (opts.input_path.empty()) {
        print_usage();
        return false;
    }
    return true;
}

} // namespace

int main(int argc, char** argv) {
    CliOptions opts;
    if (!parse_args(argc, argv, opts)) {
        return 1;
    }

    WavReader wav;
    if (!wav.open(opts.input_path.c_str())) {
        std::fprintf(stderr, "Error: failed to open WAV input '%s'\n", opts.input_path.c_str());
        return 1;
    }

    const wav_file& info = wav.info();
    if (info.channels != 2u) {
        std::fprintf(stderr, "Error: WAV input must be stereo (got %u channels)\n",
                     static_cast<unsigned>(info.channels));
        return 1;
    }

    ldac::SampleFormat sample_format = ldac::SampleFormat::S16LE;
    if (info.format == WAV_S16 && info.bytes_per_sample == 2u) {
        sample_format = ldac::SampleFormat::S16LE;
    } else if (info.format == WAV_S24 && info.bytes_per_sample == 3u) {
        sample_format = ldac::SampleFormat::S24LE;
    } else {
        std::fprintf(
            stderr,
            "Error: unsupported WAV format (expected S16LE or packed S24LE, bytes_per_sample=%u)\n",
            static_cast<unsigned>(info.bytes_per_sample));
        return 1;
    }

    const size_t frame_bytes = static_cast<size_t>(info.channels) * info.bytes_per_sample;
    if ((info.data_left % frame_bytes) != 0u) {
        std::fprintf(stderr, "Error: WAV data chunk size is not aligned to stereo frame size\n");
        return 1;
    }

    const uint32_t out_rate = opts.resample_rate ? opts.resample_rate : info.sample_rate;
    const bool use_float_pipeline = opts.use_f32 || (out_rate != info.sample_rate);
    const whbt::PcmFormat wav_pcm_fmt =
        (sample_format == ldac::SampleFormat::S24LE) ? whbt::PcmFormat::S24LE : whbt::PcmFormat::S16LE;

    ldac::StreamConfig cfg;
    cfg.sample_rate = out_rate;
    cfg.channels = info.channels;
    cfg.format = use_float_pipeline ? ldac::SampleFormat::F32LE : sample_format;
    cfg.mtu = opts.mtu;
    cfg.enable_abr = (opts.mode == CliMode::Abr);

    switch (opts.mode) {
        case CliMode::Sq:
            cfg.quality = ldac::Quality::Sq;
            break;
        case CliMode::Mq:
            cfg.quality = ldac::Quality::Mq;
            break;
        case CliMode::Hq:
        case CliMode::Switch:
        case CliMode::Abr:
            cfg.quality = ldac::Quality::Hq;
            break;
    }

    std::ofstream packet_out;
    std::string io_error;
    const bool write_packets = !opts.packets_path.empty();

    ldac::LdacStream stream;
    if (!stream.open(cfg, [&](const uint8_t* packet, size_t size) -> bool {
            if (!write_packets) {
                return true;
            }
            if (size > 0xFFFFu) {
                io_error = "RTP packet length exceeds uint16 record header";
                return false;
            }
            const uint8_t record_len[2] = {
                static_cast<uint8_t>(size & 0xFFu),
                static_cast<uint8_t>((size >> 8u) & 0xFFu),
            };
            packet_out.write(reinterpret_cast<const char*>(record_len), 2);
            packet_out.write(reinterpret_cast<const char*>(packet), static_cast<std::streamsize>(size));
            if (!packet_out) {
                io_error = "failed writing packet record to output file";
                return false;
            }
            return true;
        })) {
        std::fprintf(stderr, "Error: %s\n", stream.last_error().c_str());
        return 1;
    }

    if (write_packets) {
        packet_out.open(opts.packets_path, std::ios::binary | std::ios::trunc);
        if (!packet_out.is_open()) {
            std::fprintf(stderr, "Error: failed to open output file '%s'\n", opts.packets_path.c_str());
            return 1;
        }
    }

    constexpr size_t kChunkFrames = 197; // Non-128-aligned chunk size
    std::array<uint8_t, kChunkFrames * 6u> pcm_buf{};
    whbt::StereoResampler resampler;
    std::vector<float> f32_buf;
    std::vector<float> resampled_buf;
    if (use_float_pipeline) {
        if (!resampler.configure(info.sample_rate, out_rate)) {
            std::fprintf(stderr, "Error: failed configuring resampler\n");
            return 1;
        }
    }

    const uint64_t one_sec = info.sample_rate;
    const uint64_t two_sec = one_sec * 2u;
    const uint64_t three_sec = one_sec * 3u;
    const uint64_t tick_frames = one_sec / 50u; // Exact 20ms for 44.1/48/88.2/96 kHz

    struct SwitchPoint {
        uint64_t frame;
        ldac::Quality quality;
    };
    const std::array<SwitchPoint, 3> switch_points = {{
        {one_sec, ldac::Quality::Sq},
        {two_sec, ldac::Quality::Mq},
        {three_sec, ldac::Quality::Hq},
    }};
    size_t switch_idx = 0;
    uint64_t next_tick_frame = tick_frames;
    uint64_t frames_fed = 0;

    for (;;) {
        size_t to_read = kChunkFrames;
        if (opts.mode == CliMode::Switch && switch_idx < switch_points.size()) {
            const uint64_t until_switch = switch_points[switch_idx].frame - frames_fed;
            to_read = static_cast<size_t>((std::min)(static_cast<uint64_t>(to_read), until_switch));
        } else if (opts.mode == CliMode::Abr) {
            const uint64_t until_tick = next_tick_frame - frames_fed;
            to_read = static_cast<size_t>((std::min)(static_cast<uint64_t>(to_read), until_tick));
        }
        if (to_read > 0u && (to_read % 128u) == 0u) {
            to_read -= 1u;
        }

        const size_t got = wav.read(pcm_buf.data(), to_read);
        if (got == 0u) {
            break;
        }

        bool write_ok = false;
        if (use_float_pipeline) {
            f32_buf.resize(got * 2u);
            whbt::convert_stereo_to_f32(pcm_buf.data(), wav_pcm_fmt, got, f32_buf.data());
            resampled_buf.clear();
            const size_t out_frames = resampler.process(f32_buf.data(), got, resampled_buf);
            write_ok = (out_frames == 0u) || stream.write(resampled_buf.data(), out_frames);
        } else {
            write_ok = stream.write(pcm_buf.data(), got);
        }
        if (!write_ok) {
            if (!io_error.empty()) {
                std::fprintf(stderr, "Error: %s (%s)\n", stream.last_error().c_str(), io_error.c_str());
            } else {
                std::fprintf(stderr, "Error: %s\n", stream.last_error().c_str());
            }
            return 1;
        }
        frames_fed += got;

        if (opts.mode == CliMode::Switch &&
            switch_idx < switch_points.size() &&
            frames_fed == switch_points[switch_idx].frame) {
            if (!stream.set_quality(switch_points[switch_idx].quality)) {
                std::fprintf(stderr, "Error: %s\n", stream.last_error().c_str());
                return 1;
            }
            ++switch_idx;
        } else if (opts.mode == CliMode::Abr && frames_fed == next_tick_frame) {
            const unsigned int depth =
                (next_tick_frame >= one_sec && next_tick_frame < two_sec) ? 30u : 0u;
            if (!stream.abr_tick(depth)) {
                std::fprintf(stderr, "Error: %s\n", stream.last_error().c_str());
                return 1;
            }
            next_tick_frame += tick_frames;
        }
    }

    if (wav.info().f != nullptr && std::ferror(wav.info().f) != 0) {
        std::fprintf(stderr, "Error: I/O error while reading WAV input\n");
        return 1;
    }
    if (wav.info().data_left != 0u) {
        std::fprintf(stderr, "Error: unexpected EOF in WAV input (%llu bytes remaining)\n",
                     static_cast<unsigned long long>(wav.info().data_left));
        return 1;
    }

    if (!stream.finish()) {
        if (!io_error.empty()) {
            std::fprintf(stderr, "Error: %s (%s)\n", stream.last_error().c_str(), io_error.c_str());
        } else {
            std::fprintf(stderr, "Error: %s\n", stream.last_error().c_str());
        }
        return 1;
    }

    if (write_packets) {
        packet_out.flush();
        if (!packet_out) {
            std::fprintf(stderr, "Error: failed flushing output file '%s'\n", opts.packets_path.c_str());
            return 1;
        }
        packet_out.close();
        if (packet_out.fail()) {
            std::fprintf(stderr, "Error: failed closing output file '%s'\n", opts.packets_path.c_str());
            return 1;
        }
    }

    const ldac::StreamStats& st = stream.stats();
    std::printf(
        "encoded %llu samples/ch, %llu packets, %llu frames, %llu payload bytes\n",
        static_cast<unsigned long long>(st.input_frames),
        static_cast<unsigned long long>(st.packets_emitted),
        static_cast<unsigned long long>(st.frames_encoded),
        static_cast<unsigned long long>(st.payload_bytes));
    return 0;
}

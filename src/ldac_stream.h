#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace ldac {

inline constexpr size_t kMinMtu = 679;
inline constexpr size_t kMaxMtu = 1024;
inline constexpr uint32_t kAbrIntervalMs = 20;
inline constexpr uint32_t kDefaultSsrc = 0x4C444143u; // "LDAC"

enum class SampleFormat : uint8_t {
    S16LE = 0,
    S24LE = 1,
};

enum class Quality : uint8_t {
    Hq = 0,
    Sq = 1,
    Mq = 2,
};

struct StreamConfig {
    uint32_t sample_rate = 48000;
    uint16_t channels = 2;
    SampleFormat format = SampleFormat::S16LE;
    Quality quality = Quality::Sq;
    size_t mtu = kMinMtu;
    uint32_t ssrc = kDefaultSsrc;
    bool enable_abr = false;
};

struct StreamStats {
    uint64_t input_frames = 0;
    uint64_t frames_encoded = 0;
    uint64_t packets_emitted = 0;
    uint64_t payload_bytes = 0;
    uint64_t packet_bytes = 0;
    uint64_t abr_ticks = 0;
};

using PacketCallback = std::function<bool(const uint8_t* packet, size_t size)>;

class LdacStream {
public:
    LdacStream() noexcept;
    ~LdacStream();

    LdacStream(const LdacStream&) = delete;
    LdacStream& operator=(const LdacStream&) = delete;
    LdacStream(LdacStream&&) = delete;
    LdacStream& operator=(LdacStream&&) = delete;

    bool open(const StreamConfig& config, PacketCallback on_packet);
    bool write(const void* pcm, size_t stereo_frames);
    bool set_quality(Quality quality);
    bool abr_tick(unsigned int queue_depth);
    bool finish();

    bool is_open() const noexcept;
    bool is_finished() const noexcept;
    bool has_failed() const noexcept;
    int active_eqmid() const noexcept;
    const StreamStats& stats() const noexcept;
    const std::string& last_error() const noexcept;

    static bool is_valid_sample_rate(uint32_t sample_rate) noexcept;
    static uint32_t samples_per_frame(uint32_t sample_rate) noexcept;
    static size_t bytes_per_stereo_frame(SampleFormat format) noexcept;

private:
    enum class State : uint8_t {
        Uninitialized = 0,
        Open,
        Finished,
        Failed,
    };

    struct Impl;

    bool fail(std::string message);
    bool ensure_open();
    bool validate_encode_output(int stream_sz, int frame_num);
    bool emit_packet(int stream_sz, int frame_num);
    bool encode_lsu();

    State state_ = State::Uninitialized;
    int active_eqmid_ = -1;
    StreamStats stats_{};
    std::string last_error_;
    std::unique_ptr<Impl> impl_;
};

} // namespace ldac

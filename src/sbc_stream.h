#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace sbc {

inline constexpr size_t kDefaultMtu = 679;
inline constexpr size_t kMaxMtu = 1024;
inline constexpr uint8_t kMinBitpool = 2;
inline constexpr uint8_t kMaxBitpool = 53;
inline constexpr uint32_t kDefaultSsrc = 0x53424330u; // "SBC0"

enum class ChannelMode : uint8_t {
    Stereo = 0,
    JointStereo = 1,
    DualChannel = 2,
};

enum class AllocationMethod : uint8_t {
    Loudness = 0,
    Snr = 1,
};

struct StreamConfig {
    uint32_t sample_rate = 48000;
    uint16_t channels = 2;
    ChannelMode channel_mode = ChannelMode::JointStereo;
    uint8_t blocks = 16;
    uint8_t subbands = 8;
    uint8_t bitpool = kMaxBitpool;
    size_t mtu = kDefaultMtu;
    uint32_t ssrc = kDefaultSsrc;
    AllocationMethod allocation = AllocationMethod::Loudness;
    unsigned int max_frames_per_packet = 15;
};

struct StreamStats {
    uint64_t input_frames = 0;
    uint64_t frames_encoded = 0;
    uint64_t packets_emitted = 0;
    uint64_t payload_bytes = 0;
    uint64_t packet_bytes = 0;
};

using PacketCallback = std::function<bool(const uint8_t* packet, size_t size)>;

// Streaming A2DP SBC encoder backed by AOSP sbc_encoder.
// Only one SbcStream may be open at a time because sbc_encoder holds global
// filterbank state.
class SbcStream {
public:
    SbcStream() noexcept;
    ~SbcStream();

    SbcStream(const SbcStream&) = delete;
    SbcStream& operator=(const SbcStream&) = delete;
    SbcStream(SbcStream&&) = delete;
    SbcStream& operator=(SbcStream&&) = delete;

    bool open(const StreamConfig& config, PacketCallback on_packet);
    bool write(const int16_t* pcm, size_t stereo_frames);
    bool reset_for_resume();
    bool finish();

    bool is_open() const noexcept;
    bool is_finished() const noexcept;
    bool has_failed() const noexcept;
    size_t frame_length() const noexcept;
    uint32_t samples_per_frame() const noexcept;
    unsigned int frames_per_packet() const noexcept;
    uint32_t bitrate_kbps() const noexcept;
    const StreamStats& stats() const noexcept;
    const std::string& last_error() const noexcept;

    static bool is_valid_sample_rate(uint32_t sample_rate) noexcept;
    static size_t compute_frame_length(
        ChannelMode mode, uint8_t blocks, uint8_t subbands, uint8_t bitpool) noexcept;
    static uint32_t compute_bitrate_kbps(
        uint32_t sample_rate, ChannelMode mode, uint8_t blocks, uint8_t subbands, uint8_t bitpool) noexcept;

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
    bool encode_block();
    bool flush_pending_packet();

    State state_ = State::Uninitialized;
    size_t frame_length_ = 0;
    uint32_t samples_per_frame_ = 0;
    unsigned int frames_per_packet_ = 0;
    uint32_t bitrate_kbps_ = 0;
    StreamStats stats_{};
    std::string last_error_;
    std::unique_ptr<Impl> impl_;
};

} // namespace sbc

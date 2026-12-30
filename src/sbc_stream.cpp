#include "sbc_stream.h"

#include "avdtp_media.h"

extern "C" {
#include "sbc_encoder.h"
}

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <limits>
#include <utility>

namespace sbc {
namespace {

constexpr uint16_t kStereoChannels = 2;
constexpr size_t kRtpSbcHeaderBytes = A2DP_MEDIA_HDR_LEN;
constexpr unsigned int kMaxFramesPerPacket = 15;
constexpr uint8_t kSbcSyncWord = 0x9Cu;
constexpr size_t kMaxSamplesPerFrame = static_cast<size_t>(SBC_MAX_NUM_OF_BLOCKS) * SBC_MAX_NUM_OF_SUBBANDS;
constexpr size_t kMaxPcmBlockValues = kMaxSamplesPerFrame * kStereoChannels;
constexpr size_t kMaxPayloadBytes = kMaxMtu - kRtpSbcHeaderBytes;

std::atomic<bool> g_sbc_encoder_in_use{false};

class ActiveEncoderGuard {
public:
    ActiveEncoderGuard() noexcept = default;
    ~ActiveEncoderGuard() {
        release();
    }

    ActiveEncoderGuard(const ActiveEncoderGuard&) = delete;
    ActiveEncoderGuard& operator=(const ActiveEncoderGuard&) = delete;

    bool try_acquire() noexcept {
        bool expected = false;
        if (g_sbc_encoder_in_use.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
            owned_ = true;
            return true;
        }
        return false;
    }

    void release() noexcept {
        if (owned_) {
            owned_ = false;
            g_sbc_encoder_in_use.store(false, std::memory_order_release);
        }
    }

private:
    bool owned_ = false;
};

int16_t to_sbc_freq(uint32_t sample_rate) noexcept {
    switch (sample_rate) {
        case 44100u:
            return SBC_sf44100;
        case 48000u:
            return SBC_sf48000;
        default:
            return -1;
    }
}

int16_t to_sbc_channel_mode(ChannelMode mode) noexcept {
    switch (mode) {
        case ChannelMode::Stereo:
            return SBC_STEREO;
        case ChannelMode::JointStereo:
            return SBC_JOINT_STEREO;
        case ChannelMode::DualChannel:
            return SBC_DUAL;
    }
    return -1;
}

int16_t to_sbc_allocation(AllocationMethod alloc) noexcept {
    switch (alloc) {
        case AllocationMethod::Loudness:
            return SBC_LOUDNESS;
        case AllocationMethod::Snr:
            return SBC_SNR;
    }
    return -1;
}

bool is_valid_blocks(uint8_t blocks) noexcept {
    return blocks == 4u || blocks == 8u || blocks == 12u || blocks == 16u;
}

bool is_valid_subbands(uint8_t subbands) noexcept {
    return subbands == 4u || subbands == 8u;
}

} // namespace

struct SbcStream::Impl {
    ActiveEncoderGuard active_guard;
    StreamConfig config{};
    PacketCallback on_packet;
    avdtp_media_stream media{};
    SBC_ENC_PARAMS params{};
    size_t frame_length = 0;
    uint32_t samples_per_frame = 0;
    unsigned int frames_per_packet = 0;
    size_t block_samples = 0; // stereo frames per SBC block
    size_t partial_samples = 0;
    std::array<int16_t, kMaxPcmBlockValues> partial_buf{};
    std::array<uint8_t, kMaxPayloadBytes> payload_buf{};
    size_t payload_used = 0;
    unsigned int pending_frames = 0;
    std::array<uint8_t, kMaxMtu> packet_buf{};
};

SbcStream::SbcStream() noexcept = default;
SbcStream::~SbcStream() = default;

bool SbcStream::is_valid_sample_rate(uint32_t sample_rate) noexcept {
    return sample_rate == 44100u || sample_rate == 48000u;
}

size_t SbcStream::compute_frame_length(
    ChannelMode mode, uint8_t blocks, uint8_t subbands, uint8_t bitpool) noexcept {
    if (!is_valid_blocks(blocks) || !is_valid_subbands(subbands) ||
        bitpool < kMinBitpool || bitpool > kMaxBitpool) {
        return 0u;
    }
    const size_t nb = blocks;
    const size_t ns = subbands;
    if (mode == ChannelMode::DualChannel) {
        const size_t bits = nb * kStereoChannels * bitpool;
        return 4u + (4u * ns * kStereoChannels) / 8u + (bits + 7u) / 8u;
    }
    if (mode != ChannelMode::Stereo && mode != ChannelMode::JointStereo) {
        return 0u;
    }
    const size_t join_bits = (mode == ChannelMode::JointStereo) ? ns : 0u;
    const size_t bits = join_bits + nb * bitpool;
    return 4u + (4u * ns * kStereoChannels) / 8u + (bits + 7u) / 8u;
}

uint32_t SbcStream::compute_bitrate_kbps(
    uint32_t sample_rate, ChannelMode mode, uint8_t blocks, uint8_t subbands, uint8_t bitpool) noexcept {
    if (!is_valid_sample_rate(sample_rate)) return 0u;
    const size_t frame_len = compute_frame_length(mode, blocks, subbands, bitpool);
    if (frame_len == 0u) return 0u;
    const uint64_t spf = static_cast<uint64_t>(blocks) * subbands;
    return static_cast<uint32_t>((8ull * frame_len * sample_rate + spf * 500ull) / (spf * 1000ull));
}

bool SbcStream::is_open() const noexcept {
    return state_ == State::Open;
}

bool SbcStream::is_finished() const noexcept {
    return state_ == State::Finished;
}

bool SbcStream::has_failed() const noexcept {
    return state_ == State::Failed;
}

size_t SbcStream::frame_length() const noexcept {
    return frame_length_;
}

uint32_t SbcStream::samples_per_frame() const noexcept {
    return samples_per_frame_;
}

unsigned int SbcStream::frames_per_packet() const noexcept {
    return frames_per_packet_;
}

uint32_t SbcStream::bitrate_kbps() const noexcept {
    return bitrate_kbps_;
}

const StreamStats& SbcStream::stats() const noexcept {
    return stats_;
}

const std::string& SbcStream::last_error() const noexcept {
    return last_error_;
}

bool SbcStream::fail(std::string message) {
    state_ = State::Failed;
    last_error_ = std::move(message);
    impl_.reset();
    return false;
}

bool SbcStream::ensure_open() {
    switch (state_) {
        case State::Open:
            if (!impl_) {
                return fail("Internal error: open SBC stream has no active state");
            }
            return true;
        case State::Uninitialized:
            last_error_ = "SBC stream is not open";
            return false;
        case State::Finished:
            last_error_ = "SBC stream is already finished and cannot be reused";
            return false;
        case State::Failed:
            if (last_error_.empty()) {
                last_error_ = "SBC stream is in failed state and cannot be reused";
            }
            return false;
    }
    return fail("Internal error: invalid SBC stream state");
}

bool SbcStream::open(const StreamConfig& config, PacketCallback on_packet) {
    if (state_ != State::Uninitialized) {
        last_error_ = "SBC stream cannot be reopened; create a new SbcStream instance";
        return false;
    }
    if (!on_packet) {
        return fail("Packet callback must not be null");
    }
    if (config.channels != kStereoChannels) {
        return fail("Invalid channel count: only stereo (2 channels) is supported");
    }
    const int16_t sbc_freq = to_sbc_freq(config.sample_rate);
    if (sbc_freq < 0) {
        return fail("Invalid SBC sample rate: supported rates are 44100 and 48000 Hz");
    }
    const int16_t sbc_mode = to_sbc_channel_mode(config.channel_mode);
    if (sbc_mode < 0) {
        return fail("Invalid SBC channel mode");
    }
    const int16_t sbc_alloc = to_sbc_allocation(config.allocation);
    if (sbc_alloc < 0) {
        return fail("Invalid SBC allocation method");
    }
    if (!is_valid_blocks(config.blocks)) {
        return fail("Invalid SBC block count: supported values are 4, 8, 12, and 16");
    }
    if (!is_valid_subbands(config.subbands)) {
        return fail("Invalid SBC subband count: supported values are 4 and 8");
    }
    if (config.bitpool < kMinBitpool || config.bitpool > kMaxBitpool) {
        return fail("Invalid SBC bitpool: must be between 2 and 53");
    }
    if (config.ssrc == 0u) {
        return fail("Invalid SSRC: must be non-zero");
    }

    const size_t expected_frame_len =
        compute_frame_length(config.channel_mode, config.blocks, config.subbands, config.bitpool);
    if (expected_frame_len == 0u ||
        config.mtu > kMaxMtu ||
        config.mtu < kRtpSbcHeaderBytes + expected_frame_len) {
        return fail("Invalid MTU " + std::to_string(config.mtu) +
                    ": must fit at least one SBC frame plus 13-byte A2DP RTP header and be <= 1024");
    }

    const size_t max_payload = config.mtu - kRtpSbcHeaderBytes;
    const unsigned int cap_frames =
        (config.max_frames_per_packet >= 1u && config.max_frames_per_packet <= kMaxFramesPerPacket)
            ? config.max_frames_per_packet
            : kMaxFramesPerPacket;
    const unsigned int frames_per_pkt = static_cast<unsigned int>(
        std::clamp<size_t>(max_payload / expected_frame_len, 1u, cap_frames));

    auto next = std::make_unique<Impl>();
    if (!next->active_guard.try_acquire()) {
        return fail("Another SbcStream instance is already active in this process");
    }

    next->config = config;
    next->on_packet = std::move(on_packet);
    next->frame_length = expected_frame_len;
    next->samples_per_frame = static_cast<uint32_t>(config.blocks) * config.subbands;
    next->frames_per_packet = frames_per_pkt;
    next->block_samples = next->samples_per_frame;
    avdtp_media_init(&next->media, config.ssrc);

    std::memset(&next->params, 0, sizeof(next->params));
    next->params.s16SamplingFreq = sbc_freq;
    next->params.s16ChannelMode = sbc_mode;
    next->params.s16NumOfBlocks = config.blocks;
    next->params.s16NumOfSubBands = config.subbands;
    next->params.s16AllocationMethod = sbc_alloc;
    next->params.Format = SBC_FORMAT_GENERAL;
    next->params.u16BitRate = 328;
    SBC_Encoder_Init(&next->params);
    next->params.s16BitPool = config.bitpool;

    impl_ = std::move(next);
    frame_length_ = expected_frame_len;
    samples_per_frame_ = impl_->samples_per_frame;
    frames_per_packet_ = frames_per_pkt;
    bitrate_kbps_ = compute_bitrate_kbps(
        config.sample_rate, config.channel_mode, config.blocks, config.subbands, config.bitpool);
    stats_ = StreamStats{};
    last_error_.clear();
    state_ = State::Open;
    return true;
}

bool SbcStream::flush_pending_packet() {
    if (impl_->pending_frames == 0u) {
        return true;
    }

    const uint32_t sample_delta = impl_->pending_frames * impl_->samples_per_frame;
    const size_t payload_len = impl_->payload_used;
    const size_t packet_len = avdtp_media_packet(
        &impl_->media,
        impl_->packet_buf.data(),
        impl_->config.mtu,
        impl_->payload_buf.data(),
        payload_len,
        impl_->pending_frames,
        sample_delta);

    if (packet_len == 0u || packet_len > impl_->config.mtu ||
        packet_len != payload_len + kRtpSbcHeaderBytes) {
        return fail("avdtp_media_packet failed for SBC payload");
    }

    if (!impl_->on_packet(impl_->packet_buf.data(), packet_len)) {
        return fail("Packet callback failed (I/O or sink error)");
    }

    stats_.packets_emitted += 1u;
    stats_.frames_encoded += impl_->pending_frames;
    stats_.payload_bytes += static_cast<uint64_t>(payload_len);
    stats_.packet_bytes += static_cast<uint64_t>(packet_len);
    impl_->payload_used = 0u;
    impl_->pending_frames = 0u;
    return true;
}

bool SbcStream::encode_block() {
    if (impl_->payload_used + impl_->frame_length > impl_->payload_buf.size()) {
        return fail("SBC payload buffer overflow");
    }

    uint8_t* dst = impl_->payload_buf.data() + impl_->payload_used;
    const uint32_t encoded = SBC_Encode(&impl_->params, impl_->partial_buf.data(), dst);
    if (encoded != impl_->frame_length) {
        return fail("SBC_Encode returned unexpected frame length");
    }
    if (dst[0] != kSbcSyncWord) {
        return fail("SBC_Encode output missing 0x9C syncword");
    }

    impl_->partial_samples = 0u;
    impl_->payload_used += encoded;
    impl_->pending_frames += 1u;

    if (impl_->pending_frames == impl_->frames_per_packet) {
        return flush_pending_packet();
    }
    return true;
}

bool SbcStream::write(const int16_t* pcm, size_t stereo_frames) {
    if (!ensure_open()) {
        return false;
    }
    if (stereo_frames == 0u) {
        return true;
    }
    if (pcm == nullptr) {
        return fail("Null PCM buffer passed with non-zero frame count");
    }
    if (stereo_frames > (std::numeric_limits<size_t>::max)() / kStereoChannels) {
        return fail("PCM sample count overflow");
    }

    size_t offset = 0u;
    while (offset < stereo_frames) {
        const size_t space = impl_->block_samples - impl_->partial_samples;
        const size_t take = (std::min)(space, stereo_frames - offset);
        std::memcpy(
            impl_->partial_buf.data() + impl_->partial_samples * kStereoChannels,
            pcm + offset * kStereoChannels,
            take * kStereoChannels * sizeof(int16_t));
        impl_->partial_samples += take;
        offset += take;

        if (impl_->partial_samples == impl_->block_samples) {
            if (!encode_block()) {
                return false;
            }
        }
    }

    stats_.input_frames += static_cast<uint64_t>(stereo_frames);
    return true;
}

bool SbcStream::reset_for_resume() {
    if (!ensure_open()) {
        return false;
    }
    // Wipe pending SBC frames and reset analysis filterbank while preserving RTP clock.
    impl_->partial_samples = 0u;
    impl_->payload_used = 0u;
    impl_->pending_frames = 0u;
    impl_->partial_buf.fill(0);
    impl_->payload_buf.fill(0u);
    SBC_Encoder_Init(&impl_->params);
    impl_->params.s16BitPool = impl_->config.bitpool;
    return true;
}

bool SbcStream::finish() {
    if (!ensure_open()) {
        return false;
    }

    if (impl_->partial_samples > 0u) {
        const size_t pad_samples = impl_->block_samples - impl_->partial_samples;
        std::memset(
            impl_->partial_buf.data() + impl_->partial_samples * kStereoChannels,
            0,
            pad_samples * kStereoChannels * sizeof(int16_t));
        impl_->partial_samples = impl_->block_samples;
        if (!encode_block()) {
            return false;
        }
    }

    if (!flush_pending_packet()) {
        return false;
    }

    state_ = State::Finished;
    impl_.reset();
    return true;
}

} // namespace sbc

#include "ldac_stream.h"

#include "avdtp_media.h"

extern "C" {
#include "ldacBT.h"
#include "ldacBT_abr.h"
}

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <type_traits>
#include <utility>

namespace ldac {
namespace {

static_assert(LDACBT_ENC_LSU == 128, "Expected LDACBT_ENC_LSU to be 128 stereo samples");
static_assert(static_cast<size_t>(LDACBT_MAX_NBYTES) >= kMinMtu, "Expected LDACBT_MAX_NBYTES >= kMinMtu");
static_assert(LDACBT_EQMID_HQ == 0, "Expected LDACBT_EQMID_HQ == 0");
static_assert(LDACBT_EQMID_SQ == 1, "Expected LDACBT_EQMID_SQ == 1");
static_assert(LDACBT_EQMID_MQ == 2, "Expected LDACBT_EQMID_MQ == 2");
static_assert(std::is_same_v<uint8_t, unsigned char>, "Expected uint8_t to match unsigned char");

constexpr size_t kStereoChannels = 2;
constexpr size_t kMaxBytesPerSample = 4;
constexpr size_t kMaxLsuBytes = static_cast<size_t>(LDACBT_ENC_LSU) * kStereoChannels * kMaxBytesPerSample;
constexpr size_t kRtpLdacHeaderBytes = 13;
constexpr int kMaxFramesPerPacket = 15;
constexpr int kMaxZeroConsumeRetries = 8;
constexpr int kMaxDrainIterations = 32;

class EncoderHandle {
public:
    EncoderHandle() noexcept = default;
    explicit EncoderHandle(HANDLE_LDAC_BT handle) noexcept : handle_(handle) {}

    ~EncoderHandle() {
        reset();
    }

    EncoderHandle(const EncoderHandle&) = delete;
    EncoderHandle& operator=(const EncoderHandle&) = delete;
    EncoderHandle(EncoderHandle&&) = delete;
    EncoderHandle& operator=(EncoderHandle&&) = delete;

    void reset(HANDLE_LDAC_BT next = nullptr) noexcept {
        if (handle_ != nullptr) {
            ldacBT_free_handle(handle_);
        }
        handle_ = next;
    }

    HANDLE_LDAC_BT get() const noexcept {
        return handle_;
    }

    explicit operator bool() const noexcept {
        return handle_ != nullptr;
    }

private:
    HANDLE_LDAC_BT handle_ = nullptr;
};

class AbrHandle {
public:
    AbrHandle() noexcept = default;
    explicit AbrHandle(HANDLE_LDAC_ABR handle) noexcept : handle_(handle) {}

    ~AbrHandle() {
        reset();
    }

    AbrHandle(const AbrHandle&) = delete;
    AbrHandle& operator=(const AbrHandle&) = delete;
    AbrHandle(AbrHandle&&) = delete;
    AbrHandle& operator=(AbrHandle&&) = delete;

    void reset(HANDLE_LDAC_ABR next = nullptr) noexcept {
        if (handle_ != nullptr) {
            ldac_ABR_free_handle(handle_);
        }
        handle_ = next;
    }

    HANDLE_LDAC_ABR get() const noexcept {
        return handle_;
    }

    explicit operator bool() const noexcept {
        return handle_ != nullptr;
    }

private:
    HANDLE_LDAC_ABR handle_ = nullptr;
};

bool to_eqmid(Quality quality, int& out_eqmid) noexcept {
    switch (quality) {
        case Quality::Hq:
            out_eqmid = LDACBT_EQMID_HQ;
            return true;
        case Quality::Sq:
            out_eqmid = LDACBT_EQMID_SQ;
            return true;
        case Quality::Mq:
            out_eqmid = LDACBT_EQMID_MQ;
            return true;
    }
    return false;
}

bool to_sample_format(SampleFormat format, LDACBT_SMPL_FMT_T& out_fmt) noexcept {
    switch (format) {
        case SampleFormat::S16LE:
            out_fmt = LDACBT_SMPL_FMT_S16;
            return true;
        case SampleFormat::S24LE:
            out_fmt = LDACBT_SMPL_FMT_S24;
            return true;
        case SampleFormat::S32LE:
            out_fmt = LDACBT_SMPL_FMT_S32;
            return true;
        case SampleFormat::F32LE:
            out_fmt = LDACBT_SMPL_FMT_F32;
            return true;
    }
    return false;
}

bool to_channel_mode(ChannelMode mode, int& out_cm, uint16_t& expected_channels) noexcept {
    switch (mode) {
        case ChannelMode::Stereo:
            out_cm = LDACBT_CHANNEL_MODE_STEREO;
            expected_channels = 2u;
            return true;
        case ChannelMode::DualChannel:
            out_cm = LDACBT_CHANNEL_MODE_DUAL_CHANNEL;
            expected_channels = 2u;
            return true;
        case ChannelMode::Mono:
            out_cm = LDACBT_CHANNEL_MODE_MONO;
            expected_channels = 1u;
            return true;
    }
    return false;
}

// libldac ABR orders EQMIDs by descending bitrate: HQ(0) > SQ(1) > Q0(3) > Q1(4) > MQ(2).
int abr_quality_rank(int eqmid) noexcept {
    switch (eqmid) {
        case LDACBT_EQMID_HQ: return 0;
        case LDACBT_EQMID_SQ: return 1;
        case 3: return 2; // Q0 (492/452 kbps)
        case 4: return 3; // Q1 (396/363 kbps)
        case LDACBT_EQMID_MQ: return 4;
        default: return 5;
    }
}

} // namespace

struct LdacStream::Impl {
    StreamConfig config{};
    PacketCallback on_packet;
    avdtp_media_stream media{};
    EncoderHandle encoder;
    AbrHandle abr;
    size_t frame_bytes = 0;
    size_t lsu_bytes = 0;
    size_t partial_bytes = 0;
    alignas(16) std::array<uint8_t, kMaxLsuBytes> partial_buf{};
    std::array<unsigned char, static_cast<size_t>(LDACBT_MAX_NBYTES)> encoded_buf{};
    std::array<uint8_t, kMaxMtu> packet_buf{};
    int abr_max_eqmid = LDACBT_EQMID_HQ;
};

LdacStream::LdacStream() noexcept = default;
LdacStream::~LdacStream() = default;

bool LdacStream::is_valid_sample_rate(uint32_t sample_rate) noexcept {
    return sample_rate == 44100u || sample_rate == 48000u ||
           sample_rate == 88200u || sample_rate == 96000u;
}

uint32_t LdacStream::samples_per_frame(uint32_t sample_rate) noexcept {
    return sample_rate >= 88200u ? 256u : 128u;
}

size_t LdacStream::bytes_per_sample(SampleFormat format) noexcept {
    switch (format) {
        case SampleFormat::S16LE:
            return 2u;
        case SampleFormat::S24LE:
            return 3u;
        case SampleFormat::S32LE:
        case SampleFormat::F32LE:
            return 4u;
    }
    return 0u;
}

size_t LdacStream::bytes_per_frame(SampleFormat format, uint16_t channels) noexcept {
    if (channels != 1u && channels != kStereoChannels) {
        return 0u;
    }
    return bytes_per_sample(format) * channels;
}

size_t LdacStream::bytes_per_stereo_frame(SampleFormat format) noexcept {
    return bytes_per_frame(format, kStereoChannels);
}

bool LdacStream::is_open() const noexcept {
    return state_ == State::Open;
}

bool LdacStream::is_finished() const noexcept {
    return state_ == State::Finished;
}

bool LdacStream::has_failed() const noexcept {
    return state_ == State::Failed;
}

int LdacStream::active_eqmid() const noexcept {
    return active_eqmid_;
}

int LdacStream::active_bitrate_kbps() const noexcept {
    return active_bitrate_kbps_;
}

ChannelMode LdacStream::channel_mode() const noexcept {
    return channel_mode_;
}

SampleFormat LdacStream::sample_format() const noexcept {
    return sample_format_;
}

const StreamStats& LdacStream::stats() const noexcept {
    return stats_;
}

const std::string& LdacStream::last_error() const noexcept {
    return last_error_;
}

bool LdacStream::fail(std::string message) {
    state_ = State::Failed;
    last_error_ = std::move(message);
    impl_.reset();
    return false;
}

bool LdacStream::ensure_open() {
    switch (state_) {
        case State::Open:
            if (!impl_ || !impl_->encoder) {
                return fail("Internal error: open stream has no active encoder");
            }
            return true;
        case State::Uninitialized:
            last_error_ = "Stream is not open";
            return false;
        case State::Finished:
            last_error_ = "Stream is already finished and cannot be reused";
            return false;
        case State::Failed:
            if (last_error_.empty()) {
                last_error_ = "Stream is in failed state and cannot be reused";
            }
            return false;
    }
    return fail("Internal error: invalid stream state");
}

bool LdacStream::open(const StreamConfig& config, PacketCallback on_packet) {
    if (state_ != State::Uninitialized) {
        last_error_ = "Stream cannot be reopened; create a new LdacStream instance";
        return false;
    }
    if (!on_packet) {
        return fail("Packet callback must not be null");
    }
    int ldac_cm = LDACBT_CHANNEL_MODE_STEREO;
    uint16_t expected_channels = kStereoChannels;
    if (!to_channel_mode(config.channel_mode, ldac_cm, expected_channels)) {
        return fail("Invalid LDAC channel mode");
    }
    if (config.channels != expected_channels) {
        return fail("Invalid channel count for selected LDAC channel mode");
    }
    if (!is_valid_sample_rate(config.sample_rate)) {
        return fail("Invalid sample rate: supported rates are 44100, 48000, 88200, and 96000 Hz");
    }
    if (config.mtu < kMinMtu || config.mtu > kMaxMtu) {
        return fail("Invalid MTU " + std::to_string(config.mtu) +
                    ": must be between 679 and 1024");
    }
    if (config.ssrc == 0u) {
        return fail("Invalid SSRC: must be non-zero");
    }

    int initial_eqmid = 0;
    if (!to_eqmid(config.quality, initial_eqmid)) {
        return fail("Invalid LDAC quality mode");
    }

    int abr_max_eqmid = LDACBT_EQMID_HQ;
    if (!to_eqmid(config.abr_max_quality, abr_max_eqmid)) {
        return fail("Invalid LDAC ABR maximum quality mode");
    }
    if (config.enable_abr) {
        if (config.abr_thresholds.critical < config.abr_thresholds.dangerous_trend ||
            config.abr_thresholds.dangerous_trend < config.abr_thresholds.safety_hq_sq) {
            return fail("Invalid LDAC ABR thresholds: require critical >= dangerous_trend >= safety_hq_sq");
        }
        if (abr_quality_rank(initial_eqmid) < abr_quality_rank(abr_max_eqmid)) {
            initial_eqmid = abr_max_eqmid;
        }
    }

    LDACBT_SMPL_FMT_T smpl_fmt = LDACBT_SMPL_FMT_S16;
    if (!to_sample_format(config.format, smpl_fmt)) {
        return fail("Invalid PCM sample format: expected S16LE, S24LE, S32LE, or F32LE");
    }

    const size_t frame_bytes = bytes_per_frame(config.format, config.channels);
    if (frame_bytes == 0u) {
        return fail("Invalid frame byte width");
    }

    auto next = std::make_unique<Impl>();
    next->config = config;
    next->on_packet = std::move(on_packet);
    next->frame_bytes = frame_bytes;
    next->lsu_bytes = static_cast<size_t>(LDACBT_ENC_LSU) * frame_bytes;
    next->abr_max_eqmid = abr_max_eqmid;
    avdtp_media_init(&next->media, config.ssrc);

    next->encoder.reset(ldacBT_get_handle());
    if (!next->encoder) {
        return fail("ldacBT_get_handle failed");
    }

    const int enc_rc = ldacBT_init_handle_encode(
        next->encoder.get(),
        static_cast<int>(config.mtu),
        initial_eqmid,
        ldac_cm,
        smpl_fmt,
        static_cast<int>(config.sample_rate));
    if (enc_rc != 0) {
        return fail("ldacBT_init_handle_encode failed (MTU " +
                    std::to_string(config.mtu) + ")");
    }

    if (config.enable_abr) {
        next->abr.reset(ldac_ABR_get_handle());
        if (!next->abr) {
            return fail("ldac_ABR_get_handle failed");
        }
        const int abr_rc = ldac_ABR_Init(next->abr.get(), kAbrIntervalMs);
        if (abr_rc != 0) {
            return fail("ldac_ABR_Init failed");
        }
        const int th_rc = ldac_ABR_set_thresholds(
            next->abr.get(),
            config.abr_thresholds.critical,
            config.abr_thresholds.dangerous_trend,
            config.abr_thresholds.safety_hq_sq);
        if (th_rc != 0) {
            return fail("ldac_ABR_set_thresholds failed");
        }
    }

    const int br = ldacBT_get_bitrate(next->encoder.get());
    impl_ = std::move(next);
    active_eqmid_ = initial_eqmid;
    active_bitrate_kbps_ = br > 0 ? br : 0;
    channel_mode_ = config.channel_mode;
    sample_format_ = config.format;
    stats_ = StreamStats{};
    last_error_.clear();
    state_ = State::Open;
    return true;
}

bool LdacStream::validate_encode_output(int stream_sz, int frame_num) {
    if (stream_sz < 0 || static_cast<size_t>(stream_sz) > impl_->encoded_buf.size()) {
        return fail("ldacBT_encode returned out-of-range stream size");
    }
    if (frame_num < 0) {
        return fail("ldacBT_encode returned negative frame count");
    }
    if ((stream_sz > 0) != (frame_num > 0)) {
        return fail("ldacBT_encode returned inconsistent stream size and frame count");
    }
    if (frame_num > kMaxFramesPerPacket) {
        return fail("ldacBT_encode returned frame count exceeding A2DP packet limit (15)");
    }
    return true;
}

bool LdacStream::emit_packet(int stream_sz, int frame_num) {
    const uint32_t spf = samples_per_frame(impl_->config.sample_rate);
    const uint32_t sample_delta = static_cast<uint32_t>(frame_num) * spf;
    const size_t payload_len = static_cast<size_t>(stream_sz);

    const size_t packet_len = avdtp_media_packet(
        &impl_->media,
        impl_->packet_buf.data(),
        impl_->config.mtu,
        impl_->encoded_buf.data(),
        payload_len,
        static_cast<unsigned>(frame_num),
        sample_delta);

    if (packet_len == 0u) {
        return fail("avdtp_media_packet failed (MTU exceeded or invalid frame metadata)");
    }
    if (packet_len > impl_->config.mtu || packet_len != payload_len + kRtpLdacHeaderBytes) {
        return fail("avdtp_media_packet returned unexpected packet length");
    }

    if (!impl_->on_packet(impl_->packet_buf.data(), packet_len)) {
        return fail("Packet callback failed (I/O or sink error)");
    }

    stats_.packets_emitted += 1u;
    stats_.frames_encoded += static_cast<uint64_t>(frame_num);
    stats_.payload_bytes += static_cast<uint64_t>(payload_len);
    stats_.packet_bytes += static_cast<uint64_t>(packet_len);
    return true;
}

bool LdacStream::encode_lsu() {
    for (int attempt = 0; attempt < kMaxZeroConsumeRetries; ++attempt) {
        int pcm_used = 0;
        int stream_sz = 0;
        int frame_num = 0;

        const int rc = ldacBT_encode(
            impl_->encoder.get(),
            impl_->partial_buf.data(),
            &pcm_used,
            impl_->encoded_buf.data(),
            &stream_sz,
            &frame_num);
        if (rc != 0) {
            return fail("ldacBT_encode failed");
        }
        if (pcm_used < 0 || static_cast<size_t>(pcm_used) > impl_->lsu_bytes) {
            return fail("ldacBT_encode returned out-of-range pcm_used");
        }
        if ((static_cast<size_t>(pcm_used) % impl_->frame_bytes) != 0u) {
            return fail("ldacBT_encode returned misaligned pcm_used");
        }
        if (!validate_encode_output(stream_sz, frame_num)) {
            return false;
        }

        if (stream_sz > 0) {
            const int br = ldacBT_get_bitrate(impl_->encoder.get());
            if (br > 0) active_bitrate_kbps_ = br;
            if (!emit_packet(stream_sz, frame_num)) {
                return false;
            }
        }

        const size_t used = static_cast<size_t>(pcm_used);
        if (used == impl_->lsu_bytes) {
            impl_->partial_bytes = 0u;
            return true;
        }
        if (used > 0u) {
            const size_t leftover = impl_->lsu_bytes - used;
            std::memmove(
                impl_->partial_buf.data(),
                impl_->partial_buf.data() + used,
                leftover);
            impl_->partial_bytes = leftover;
            return true;
        }
        if (stream_sz == 0) {
            return fail("ldacBT_encode made no progress (0 bytes consumed and 0 bytes output)");
        }
    }

    return fail("ldacBT_encode exceeded retry limit without consuming input block");
}

bool LdacStream::write(const void* pcm, size_t stereo_frames) {
    if (!ensure_open()) {
        return false;
    }
    if (stereo_frames == 0u) {
        return true;
    }
    if (pcm == nullptr) {
        return fail("Null PCM buffer passed with non-zero frame count");
    }
    if (stereo_frames > (std::numeric_limits<size_t>::max)() / impl_->frame_bytes) {
        return fail("PCM input byte count overflow");
    }

    const auto* src = static_cast<const uint8_t*>(pcm);
    size_t remaining = stereo_frames * impl_->frame_bytes;

    while (remaining > 0u) {
        const size_t space = impl_->lsu_bytes - impl_->partial_bytes;
        const size_t take = (std::min)(space, remaining);
        std::memcpy(impl_->partial_buf.data() + impl_->partial_bytes, src, take);
        impl_->partial_bytes += take;
        src += take;
        remaining -= take;

        if (impl_->partial_bytes == impl_->lsu_bytes) {
            if (!encode_lsu()) {
                return false;
            }
        }
    }

    stats_.input_frames += static_cast<uint64_t>(stereo_frames);
    return true;
}

bool LdacStream::set_quality(Quality quality) {
    if (!ensure_open()) {
        return false;
    }
    if (impl_->config.enable_abr) {
        return fail("Manual quality change is not allowed while ABR mode is enabled");
    }

    int eqmid = 0;
    if (!to_eqmid(quality, eqmid)) {
        return fail("Invalid LDAC quality mode");
    }

    const int rc = ldacBT_set_eqmid(impl_->encoder.get(), eqmid);
    if (rc != 0) {
        return fail("ldacBT_set_eqmid failed");
    }

    active_eqmid_ = eqmid;
    const int br = ldacBT_get_bitrate(impl_->encoder.get());
    if (br > 0) active_bitrate_kbps_ = br;
    return true;
}

bool LdacStream::abr_tick(unsigned int queue_depth) {
    if (!ensure_open()) {
        return false;
    }
    if (!impl_->config.enable_abr || !impl_->abr) {
        return fail("ABR mode is not enabled on this stream");
    }

    int eqmid = ldac_ABR_Proc(
        impl_->encoder.get(),
        impl_->abr.get(),
        queue_depth,
        1u);
    if (eqmid < 0) {
        return fail("ldac_ABR_Proc failed");
    }
    if (abr_quality_rank(eqmid) < abr_quality_rank(impl_->abr_max_eqmid)) {
        if (ldacBT_set_eqmid(impl_->encoder.get(), impl_->abr_max_eqmid) != 0) {
            return fail("ldacBT_set_eqmid ceiling clamp failed");
        }
        eqmid = impl_->abr_max_eqmid;
    }

    active_eqmid_ = eqmid;
    const int br = ldacBT_get_bitrate(impl_->encoder.get());
    if (br > 0) active_bitrate_kbps_ = br;
    stats_.abr_ticks += 1u;
    return true;
}

bool LdacStream::reset_for_resume() {
    if (!ensure_open()) {
        return false;
    }

    int ldac_cm = LDACBT_CHANNEL_MODE_STEREO;
    uint16_t expected_channels = kStereoChannels;
    LDACBT_SMPL_FMT_T smpl_fmt = LDACBT_SMPL_FMT_S16;
    if (!to_channel_mode(impl_->config.channel_mode, ldac_cm, expected_channels) ||
        !to_sample_format(impl_->config.format, smpl_fmt)) {
        return fail("Invalid cached LDAC configuration during resume reset");
    }

    int restart_eqmid = LDACBT_EQMID_SQ;
    if (impl_->config.enable_abr) {
        (void)to_eqmid(impl_->config.quality, restart_eqmid);
        if (abr_quality_rank(restart_eqmid) < abr_quality_rank(impl_->abr_max_eqmid)) {
            restart_eqmid = impl_->abr_max_eqmid;
        }
    } else if (active_eqmid_ == LDACBT_EQMID_HQ || active_eqmid_ == LDACBT_EQMID_SQ ||
               active_eqmid_ == LDACBT_EQMID_MQ) {
        restart_eqmid = active_eqmid_;
    } else {
        (void)to_eqmid(impl_->config.quality, restart_eqmid);
    }

    // Clear partial PCM and MDCT overlap buffers while preserving RTP seq/timestamp/ssrc.
    impl_->partial_bytes = 0u;
    impl_->partial_buf.fill(0u);
    ldacBT_close_handle(impl_->encoder.get());
    const int enc_rc = ldacBT_init_handle_encode(
        impl_->encoder.get(),
        static_cast<int>(impl_->config.mtu),
        restart_eqmid,
        ldac_cm,
        smpl_fmt,
        static_cast<int>(impl_->config.sample_rate));
    if (enc_rc != 0) {
        return fail("ldacBT_init_handle_encode failed during resume reset");
    }

    if (impl_->config.enable_abr && impl_->abr) {
        if (ldac_ABR_Init(impl_->abr.get(), kAbrIntervalMs) != 0 ||
            ldac_ABR_set_thresholds(
                impl_->abr.get(),
                impl_->config.abr_thresholds.critical,
                impl_->config.abr_thresholds.dangerous_trend,
                impl_->config.abr_thresholds.safety_hq_sq) != 0) {
            return fail("ldac_ABR_Init failed during resume reset");
        }
    }

    active_eqmid_ = restart_eqmid;
    const int br = ldacBT_get_bitrate(impl_->encoder.get());
    if (br > 0) active_bitrate_kbps_ = br;
    return true;
}

bool LdacStream::finish() {
    if (!ensure_open()) {
        return false;
    }

    if (impl_->partial_bytes > 0u) {
        const size_t pad_bytes = impl_->lsu_bytes - impl_->partial_bytes;
        std::memset(impl_->partial_buf.data() + impl_->partial_bytes, 0, pad_bytes);
        impl_->partial_bytes = impl_->lsu_bytes;
        if (!encode_lsu()) {
            return false;
        }
        if (impl_->partial_bytes != 0u) {
            return fail("ldacBT_encode did not consume final padded PCM block");
        }
    }

    if (stats_.input_frames > 0u) {
        bool drained = false;
        for (int iter = 0; iter < kMaxDrainIterations; ++iter) {
            int pcm_used = 0;
            int stream_sz = 0;
            int frame_num = 0;

            const int rc = ldacBT_encode(
                impl_->encoder.get(),
                nullptr,
                &pcm_used,
                impl_->encoded_buf.data(),
                &stream_sz,
                &frame_num);
            if (rc != 0) {
                return fail("ldacBT_encode failed while draining stream");
            }
            if (pcm_used != 0) {
                return fail("ldacBT_encode reported non-zero pcm_used during NULL drain");
            }
            if (!validate_encode_output(stream_sz, frame_num)) {
                return false;
            }
            if (stream_sz == 0) {
                drained = true;
                break;
            }
            if (!emit_packet(stream_sz, frame_num)) {
                return false;
            }
        }
        if (!drained) {
            return fail("ldacBT_encode exceeded drain iteration limit");
        }
    }

    state_ = State::Finished;
    impl_.reset();
    return true;
}

} // namespace ldac

#include "audio_pipeline.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace whbt {
namespace {

constexpr double kPi = 3.14159265358979323846;

inline float sanitize_f32(float v) noexcept {
    if (!std::isfinite(v)) return 0.0f;
    if (v > 1.0f) return 1.0f;
    if (v < -1.0f) return -1.0f;
    return v;
}

} // namespace

size_t pcm_bytes_per_sample(PcmFormat format) noexcept {
    switch (format) {
        case PcmFormat::S16LE: return 2u;
        case PcmFormat::S24LE: return 3u;
        case PcmFormat::S32LE:
        case PcmFormat::F32LE: return 4u;
    }
    return 0u;
}

size_t pcm_bytes_per_stereo_frame(PcmFormat format) noexcept {
    return pcm_bytes_per_sample(format) * 2u;
}

void convert_stereo_to_f32(const void* src, PcmFormat src_format, size_t frames, float* dst) noexcept {
    if (!src || !dst || frames == 0u) return;
    const size_t samples = frames * 2u;
    switch (src_format) {
        case PcmFormat::S16LE: {
            const auto* in = static_cast<const int16_t*>(src);
            constexpr float kScale = 1.0f / 32768.0f;
            for (size_t i = 0; i < samples; ++i) {
                dst[i] = static_cast<float>(in[i]) * kScale;
            }
            break;
        }
        case PcmFormat::S24LE: {
            const auto* in = static_cast<const uint8_t*>(src);
            constexpr float kScale = 1.0f / 8388608.0f;
            for (size_t i = 0; i < samples; ++i) {
                const uint32_t raw = static_cast<uint32_t>(in[i * 3u]) |
                                     (static_cast<uint32_t>(in[i * 3u + 1u]) << 8) |
                                     (static_cast<uint32_t>(in[i * 3u + 2u]) << 16);
                const int32_t signed_val = static_cast<int32_t>(raw << 8) >> 8;
                dst[i] = static_cast<float>(signed_val) * kScale;
            }
            break;
        }
        case PcmFormat::S32LE: {
            const auto* in = static_cast<const int32_t*>(src);
            constexpr double kScale = 1.0 / 2147483648.0;
            for (size_t i = 0; i < samples; ++i) {
                dst[i] = static_cast<float>(static_cast<double>(in[i]) * kScale);
            }
            break;
        }
        case PcmFormat::F32LE: {
            const auto* in = static_cast<const float*>(src);
            for (size_t i = 0; i < samples; ++i) {
                dst[i] = sanitize_f32(in[i]);
            }
            break;
        }
    }
}

void convert_f32_to_s16(const float* src, size_t frames, int16_t* dst) noexcept {
    if (!src || !dst || frames == 0u) return;
    const size_t samples = frames * 2u;
    for (size_t i = 0; i < samples; ++i) {
        const float clamped = sanitize_f32(src[i]);
        const long v = std::lrintf(clamped * 32768.0f);
        if (v > 32767L) dst[i] = 32767;
        else if (v < -32768L) dst[i] = -32768;
        else dst[i] = static_cast<int16_t>(v);
    }
}

void convert_f32_to_s24(const float* src, size_t frames, uint8_t* dst) noexcept {
    if (!src || !dst || frames == 0u) return;
    const size_t samples = frames * 2u;
    for (size_t i = 0; i < samples; ++i) {
        const double clamped = static_cast<double>(sanitize_f32(src[i]));
        long long v = std::llround(clamped * 8388608.0);
        if (v > 8388607LL) v = 8388607LL;
        else if (v < -8388608LL) v = -8388608LL;
        const uint32_t u = static_cast<uint32_t>(static_cast<int32_t>(v));
        dst[i * 3u] = static_cast<uint8_t>(u & 0xFFu);
        dst[i * 3u + 1u] = static_cast<uint8_t>((u >> 8) & 0xFFu);
        dst[i * 3u + 2u] = static_cast<uint8_t>((u >> 16) & 0xFFu);
    }
}

void convert_f32_to_s32(const float* src, size_t frames, int32_t* dst) noexcept {
    if (!src || !dst || frames == 0u) return;
    const size_t samples = frames * 2u;
    for (size_t i = 0; i < samples; ++i) {
        const double clamped = static_cast<double>(sanitize_f32(src[i]));
        long long v = std::llround(clamped * 2147483648.0);
        if (v > 2147483647LL) v = 2147483647LL;
        else if (v < -2147483648LL) v = -2147483648LL;
        dst[i] = static_cast<int32_t>(v);
    }
}

bool is_silence_f32(const float* stereo_pcm, size_t frames, float threshold) noexcept {
    if (!stereo_pcm || frames == 0u) return true;
    const size_t samples = frames * 2u;
    for (size_t i = 0; i < samples; ++i) {
        if (std::fabs(stereo_pcm[i]) > threshold) return false;
    }
    return true;
}

// ---- StereoResampler ------------------------------------------------------

bool StereoResampler::configure(uint32_t in_rate, uint32_t out_rate) {
    if (in_rate == 0u || out_rate == 0u) {
        configured_ = false;
        return false;
    }
    if (configured_ && in_rate_ == in_rate && out_rate_ == out_rate) {
        return true;
    }
    in_rate_ = in_rate;
    out_rate_ = out_rate;
    configured_ = true;
    passthrough_ = (in_rate == out_rate);
    step_ = static_cast<double>(in_rate) / static_cast<double>(out_rate);

    if (passthrough_) {
        hist_.clear();
        table_.clear();
        pos_ = 0.0;
        return true;
    }

    const double cutoff = (std::min)(1.0, static_cast<double>(out_rate) / static_cast<double>(in_rate)) * 0.95;
    table_.resize(static_cast<size_t>(kPhases) + 1u);
    for (int p = 0; p <= kPhases; ++p) {
        const double frac = static_cast<double>(p) / static_cast<double>(kPhases);
        double norm = 0.0;
        std::array<double, kTaps> row{};
        for (int k = 0; k < kTaps; ++k) {
            const double t = static_cast<double>(k - kHalfTaps + 1) - frac;
            if (std::fabs(t) >= static_cast<double>(kHalfTaps)) {
                row[static_cast<size_t>(k)] = 0.0;
                continue;
            }
            const double x = cutoff * t;
            const double sinc = std::fabs(x) < 1e-9 ? 1.0 : std::sin(kPi * x) / (kPi * x);
            const double w = 0.42 +
                             0.5 * std::cos(kPi * t / static_cast<double>(kHalfTaps)) +
                             0.08 * std::cos(2.0 * kPi * t / static_cast<double>(kHalfTaps));
            const double tap = cutoff * sinc * w;
            row[static_cast<size_t>(k)] = tap;
            norm += tap;
        }
        const double inv_norm = (std::fabs(norm) > 1e-12) ? (1.0 / norm) : 1.0;
        for (int k = 0; k < kTaps; ++k) {
            table_[static_cast<size_t>(p)][static_cast<size_t>(k)] =
                static_cast<float>(row[static_cast<size_t>(k)] * inv_norm);
        }
    }

    reset();
    return true;
}

void StereoResampler::reset() noexcept {
    if (!configured_ || passthrough_) {
        hist_.clear();
        pos_ = 0.0;
        return;
    }
    hist_.assign(static_cast<size_t>(kHalfTaps) * 2u, 0.0f);
    pos_ = static_cast<double>(kHalfTaps);
}

size_t StereoResampler::process(const float* in_stereo, size_t in_frames, std::vector<float>& out_stereo) {
    if (!configured_ || !in_stereo || in_frames == 0u) return 0u;
    const size_t before = out_stereo.size();

    if (passthrough_) {
        out_stereo.reserve(before + in_frames * 2u);
        for (size_t i = 0; i < in_frames * 2u; ++i) {
            out_stereo.push_back(sanitize_f32(in_stereo[i]));
        }
        return in_frames;
    }

    const size_t old_size = hist_.size();
    hist_.resize(old_size + in_frames * 2u);
    for (size_t i = 0; i < in_frames * 2u; ++i) {
        hist_[old_size + i] = sanitize_f32(in_stereo[i]);
    }

    const size_t have_frames = hist_.size() / 2u;
    const size_t est_out = static_cast<size_t>(std::ceil(static_cast<double>(in_frames) / step_)) + 4u;
    out_stereo.reserve(before + est_out * 2u);

    while (pos_ + static_cast<double>(kHalfTaps) < static_cast<double>(have_frames)) {
        const auto center = static_cast<int64_t>(std::floor(pos_));
        const double frac = pos_ - static_cast<double>(center);
        const double phase_f = frac * static_cast<double>(kPhases);
        const int idx = (std::min)(static_cast<int>(phase_f), kPhases - 1);
        const float alpha = static_cast<float>(phase_f - static_cast<double>(idx));
        const float inv_alpha = 1.0f - alpha;
        const auto& t0 = table_[static_cast<size_t>(idx)];
        const auto& t1 = table_[static_cast<size_t>(idx + 1)];

        const size_t base = static_cast<size_t>(center - kHalfTaps + 1) * 2u;
        const float* x = hist_.data() + base;
        float acc_l = 0.0f;
        float acc_r = 0.0f;
        for (int k = 0; k < kTaps; ++k) {
            const float w = inv_alpha * t0[static_cast<size_t>(k)] + alpha * t1[static_cast<size_t>(k)];
            acc_l += w * x[static_cast<size_t>(k) * 2u];
            acc_r += w * x[static_cast<size_t>(k) * 2u + 1u];
        }
        out_stereo.push_back(sanitize_f32(acc_l));
        out_stereo.push_back(sanitize_f32(acc_r));
        pos_ += step_;
    }

    const auto keep_from = static_cast<int64_t>(std::floor(pos_)) - kHalfTaps;
    if (keep_from > 0) {
        const auto drop_frames = static_cast<size_t>(keep_from);
        hist_.erase(hist_.begin(), hist_.begin() + static_cast<ptrdiff_t>(drop_frames * 2u));
        pos_ -= static_cast<double>(drop_frames);
    }

    return (out_stereo.size() - before) / 2u;
}

// ---- FloatPcmRingBuffer ---------------------------------------------------

size_t FloatPcmRingBuffer::frames_for_ms(uint32_t sample_rate, uint32_t duration_ms) noexcept {
    if (sample_rate == 0u || duration_ms == 0u) return 256u;
    const uint64_t frames = (static_cast<uint64_t>(sample_rate) * duration_ms) / 1000ull;
    return static_cast<size_t>(std::clamp<uint64_t>(frames, 256ull, 38400ull));
}

FloatPcmRingBuffer::FloatPcmRingBuffer(size_t capacity_frames) {
    set_capacity(capacity_frames);
}

void FloatPcmRingBuffer::set_capacity(size_t capacity_frames) {
    const size_t cap = (std::max)(capacity_frames, size_t{256});
    if (cap == capacity_) return;
    std::vector<float> next(cap * 2u, 0.0f);
    const size_t keep = (std::min)(count_, cap);
    if (count_ > cap) overrun_frames_ += (count_ - cap);
    for (size_t i = 0; i < keep; ++i) {
        const size_t src = ((head_ + i) % capacity_) * 2u;
        next[i * 2u] = storage_[src];
        next[i * 2u + 1u] = storage_[src + 1u];
    }
    storage_ = std::move(next);
    capacity_ = cap;
    head_ = 0u;
    count_ = keep;
}

size_t FloatPcmRingBuffer::push(const float* stereo_f32, size_t frames) {
    if (!stereo_f32 || !frames || !capacity_) return 0u;
    const size_t free_frames = capacity_ - count_;
    const size_t accept = (std::min)(frames, free_frames);
    if (frames > accept) overrun_frames_ += (frames - accept);
    for (size_t i = 0; i < accept; ++i) {
        const size_t dst = ((head_ + count_ + i) % capacity_) * 2u;
        storage_[dst] = stereo_f32[i * 2u];
        storage_[dst + 1u] = stereo_f32[i * 2u + 1u];
    }
    count_ += accept;
    return accept;
}

size_t FloatPcmRingBuffer::pop(float* stereo_out, size_t frames) {
    if (!stereo_out || !frames) return 0u;
    if (count_ < frames) ++underrun_events_;
    const size_t take = (std::min)(frames, count_);
    for (size_t i = 0; i < take; ++i) {
        const size_t src = ((head_ + i) % capacity_) * 2u;
        stereo_out[i * 2u] = storage_[src];
        stereo_out[i * 2u + 1u] = storage_[src + 1u];
    }
    head_ = (head_ + take) % capacity_;
    count_ -= take;
    return take;
}

void FloatPcmRingBuffer::drop_oldest(size_t frames) noexcept {
    const size_t n = (std::min)(frames, count_);
    head_ = (head_ + n) % capacity_;
    count_ -= n;
}

void FloatPcmRingBuffer::clear() noexcept {
    head_ = 0u;
    count_ = 0u;
    if (!storage_.empty()) {
        std::fill(storage_.begin(), storage_.end(), 0.0f);
    }
}

// ---- RealTimePacer --------------------------------------------------------

uint64_t RealTimePacer::ns_to_frames(uint64_t ns, uint32_t sample_rate) noexcept {
    constexpr uint64_t kNsPerSec = 1000000000ull;
    const uint64_t sec = ns / kNsPerSec;
    const uint64_t rem = ns % kNsPerSec;
    return sec * sample_rate + (rem * sample_rate) / kNsPerSec;
}

uint64_t RealTimePacer::frames_to_ns_ceil(uint64_t frames, uint32_t sample_rate) noexcept {
    constexpr uint64_t kNsPerSec = 1000000000ull;
    const uint64_t sec = frames / sample_rate;
    const uint64_t rem = frames % sample_rate;
    return sec * kNsPerSec + (rem * kNsPerSec + sample_rate - 1ull) / sample_rate;
}

void RealTimePacer::start(uint32_t sample_rate, Time now, uint32_t max_burst_ms) noexcept {
    if (sample_rate == 0u) {
        stop();
        return;
    }
    sample_rate_ = sample_rate;
    const uint64_t burst = (static_cast<uint64_t>(sample_rate) * (std::max)(max_burst_ms, uint32_t{5})) / 1000ull;
    max_burst_frames_ = static_cast<size_t>((std::max)(burst, uint64_t{128}));
    anchor_ = now;
    emitted_frames_ = 0u;
    stall_clamps_ = 0u;
    active_ = true;
}

void RealTimePacer::stop() noexcept {
    active_ = false;
    sample_rate_ = 0u;
    max_burst_frames_ = 0u;
    emitted_frames_ = 0u;
}

size_t RealTimePacer::due_frames(Time now) noexcept {
    if (!active_ || sample_rate_ == 0u || now <= anchor_) return 0u;
    const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(now - anchor_).count();
    if (elapsed <= 0) return 0u;
    const uint64_t target = ns_to_frames(static_cast<uint64_t>(elapsed), sample_rate_);
    if (target <= emitted_frames_) return 0u;
    const uint64_t delta = target - emitted_frames_;
    if (delta > max_burst_frames_) {
        // Re-anchor smoothly after a long OS stall without bursting stale audio.
        // The margin ignores a source clock that is slightly slower than this clock.
        if (delta > max_burst_frames_ + max_burst_frames_ / 4u) ++stall_clamps_;
        emitted_frames_ = target - max_burst_frames_;
        return max_burst_frames_;
    }
    return static_cast<size_t>(delta);
}

void RealTimePacer::consume(size_t frames) noexcept {
    if (!active_) return;
    emitted_frames_ += frames;
}

RealTimePacer::Time RealTimePacer::next_due_time(size_t min_frames) const noexcept {
    if (!active_ || sample_rate_ == 0u) return (Time::max)();
    const uint64_t need = emitted_frames_ + (std::max)(min_frames, size_t{1});
    const uint64_t ns = frames_to_ns_ceil(need, sample_rate_);
    return anchor_ + std::chrono::nanoseconds(ns);
}

} // namespace whbt

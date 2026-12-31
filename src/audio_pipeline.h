#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace whbt {

enum class PcmFormat : uint8_t {
    S16LE = 0,
    S24LE = 1,
    S32LE = 2,
    F32LE = 3,
};

size_t pcm_bytes_per_sample(PcmFormat format) noexcept;
size_t pcm_bytes_per_stereo_frame(PcmFormat format) noexcept;

// Interleaved stereo PCM format conversion helpers.
// All float paths sanitize non-finite inputs to 0.0f and clamp to [-1.0f, 1.0f].
void convert_stereo_to_f32(const void* src, PcmFormat src_format, size_t frames, float* dst) noexcept;
void convert_f32_to_s16(const float* src, size_t frames, int16_t* dst) noexcept;
void convert_f32_to_s24(const float* src, size_t frames, uint8_t* dst) noexcept;
void convert_f32_to_s32(const float* src, size_t frames, int32_t* dst) noexcept;
bool is_silence_f32(const float* stereo_pcm, size_t frames, float threshold = 1e-5f) noexcept;

// Streaming stereo polyphase Blackman-windowed sinc resampler (32 taps, 256 phases).
// When in_rate == out_rate, operates as bit-exact passthrough with zero delay.
class StereoResampler {
public:
    static constexpr int kHalfTaps = 16;
    static constexpr int kTaps = kHalfTaps * 2;
    static constexpr int kPhases = 256;

    StereoResampler() noexcept = default;

    bool configure(uint32_t in_rate, uint32_t out_rate);
    void reset() noexcept;

    bool is_configured() const noexcept { return configured_; }
    bool is_resampling() const noexcept { return configured_ && !passthrough_; }
    uint32_t input_rate() const noexcept { return in_rate_; }
    uint32_t output_rate() const noexcept { return out_rate_; }

    // Appends resampled stereo float32 frames to `out_stereo`. Returns output frames appended.
    size_t process(const float* in_stereo, size_t in_frames, std::vector<float>& out_stereo);

private:
    bool configured_ = false;
    bool passthrough_ = true;
    uint32_t in_rate_ = 0;
    uint32_t out_rate_ = 0;
    double step_ = 1.0;
    double pos_ = 0.0;
    std::vector<float> hist_;
    std::vector<std::array<float, kTaps>> table_;
};

// Bounded stereo float32 ring buffer preserving 24-bit/float Hi-Res precision.
// Scales cleanly to any sample rate and wipes storage on clear().
class FloatPcmRingBuffer {
public:
    static size_t frames_for_ms(uint32_t sample_rate, uint32_t duration_ms) noexcept;

    explicit FloatPcmRingBuffer(size_t capacity_frames = 1920);
    void set_capacity(size_t capacity_frames);
    size_t capacity() const noexcept { return capacity_; }
    size_t size() const noexcept { return count_; }
    size_t push(const float* stereo_f32, size_t frames);
    size_t pop(float* stereo_out, size_t frames);
    void drop_oldest(size_t frames) noexcept;
    void clear() noexcept;

    uint64_t overrun_frames() const noexcept { return overrun_frames_; }
    uint64_t underrun_events() const noexcept { return underrun_events_; }

private:
    std::vector<float> storage_;
    size_t capacity_ = 0;
    size_t head_ = 0;
    size_t count_ = 0;
    uint64_t overrun_frames_ = 0;
    uint64_t underrun_events_ = 0;
};

// Integer-rational sample-clock pacer for real-time A2DP media emission.
// Guarantees zero cumulative clock drift over long playback sessions and clamps
// bursts after OS scheduling stalls so Bluetooth ACL queues are never flooded.
class RealTimePacer {
public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;

    void start(uint32_t sample_rate, Time now, uint32_t max_burst_ms = 40) noexcept;
    void stop() noexcept;
    bool active() const noexcept { return active_; }
    uint32_t sample_rate() const noexcept { return sample_rate_; }
    uint64_t emitted_frames() const noexcept { return emitted_frames_; }
    uint64_t stall_clamps() const noexcept { return stall_clamps_; }

    // Computes stereo frames currently due at `now`, clamping large OS stalls.
    size_t due_frames(Time now) noexcept;
    // Records frames actually fed into the codec pipeline.
    void consume(size_t frames) noexcept;
    // Returns earliest time when at least `min_frames` will be due.
    Time next_due_time(size_t min_frames) const noexcept;

private:
    static uint64_t ns_to_frames(uint64_t ns, uint32_t sample_rate) noexcept;
    static uint64_t frames_to_ns_ceil(uint64_t frames, uint32_t sample_rate) noexcept;

    bool active_ = false;
    uint32_t sample_rate_ = 0;
    size_t max_burst_frames_ = 0;
    Time anchor_{};
    uint64_t emitted_frames_ = 0;
    uint64_t stall_clamps_ = 0;
};

} // namespace whbt

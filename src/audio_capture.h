#pragma once

#include "audio_pipeline.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace whbt {

struct AudioEndpointInfo {
    std::string id;
    std::string friendly_name;
    uint32_t mix_sample_rate = 0;
    uint16_t mix_channels = 0;
    uint16_t mix_bits_per_sample = 0;
    bool mix_is_float = false;
    bool is_default_console = false;
    bool is_default_communications = false;
    bool is_bluetooth = false;
    bool is_hfp_handsfree = false;
};

// Pure helper for classifying Bluetooth stereo vs Hands-Free (HFP) endpoints.
// `enumerator` is the PnP enumerator of the endpoint device (BTHENUM, BTHHFENUM, USB, ...).
void classify_endpoint_name(const std::string& friendly_name,
                            bool& out_is_bluetooth,
                            bool& out_is_hfp,
                            const std::string& enumerator = {}) noexcept;

// Read-only enumeration of active Windows render audio endpoints via MMDevice/WASAPI.
// Performs zero audio playback, volume, or default-device changes.
bool enumerate_render_endpoints_readonly(std::vector<AudioEndpointInfo>& out_endpoints,
                                         std::string& error);

// Converts an arbitrary interleaved PCM/IEEE-float buffer (1..N channels, 16/24/32-bit)
// into sanitized interleaved stereo float32 frames (mono duplicated, >2ch takes FL/FR).
void normalize_to_stereo_f32(const uint8_t* src,
                             size_t frames,
                             uint16_t in_channels,
                             uint16_t bits_per_sample,
                             bool is_float,
                             bool is_silent_flag,
                             std::vector<float>& out_stereo);

// Abstract real-time stereo float32 audio feed into ServiceHost.
class AudioFeedSource {
public:
    virtual ~AudioFeedSource() = default;
    virtual bool open(std::string& error) = 0;
    virtual void close() = 0;
    virtual bool is_open() const noexcept = 0;
    virtual uint32_t sample_rate() const noexcept = 0;
    virtual std::string description() const = 0;
    virtual std::string endpoint_name() const { return {}; }
    virtual bool is_hfp_active() const noexcept { return false; }

    // Appends available stereo float32 frames to `out_stereo`.
    // Returns false on fatal device removal / EOF (recoverable device switch handled internally).
    virtual bool read_frames(std::vector<float>& out_stereo, uint32_t wait_ms) = 0;
    virtual void flush() = 0;
};

// Live Windows Audio Engine (WASAPI shared-mode loopback) capture source.
// Automatically handles default endpoint switches and device invalidation without
// mutating Windows audio routing or triggering loopback duplication.
class WasapiLoopbackSource final : public AudioFeedSource {
public:
    explicit WasapiLoopbackSource(std::string endpoint_match = {},
                                  std::string exclude_endpoint_id = {});
    ~WasapiLoopbackSource() override;

    bool open(std::string& error) override;
    void close() override;
    bool is_open() const noexcept override;
    uint32_t sample_rate() const noexcept override;
    std::string description() const override;
    std::string endpoint_name() const override;
    bool is_hfp_active() const noexcept override;
    bool read_frames(std::vector<float>& out_stereo, uint32_t wait_ms) override;
    void flush() override;

private:
    struct Impl;
    std::string endpoint_match_;
    std::string exclude_endpoint_id_;
    std::unique_ptr<Impl> impl_;
};

// WAV file source supporting PCM 16/24/32-bit and IEEE float 32-bit, mono or stereo,
// optionally paced to wall clock or unpaced for deterministic tests.
class WavFileAudioSource final : public AudioFeedSource {
public:
    explicit WavFileAudioSource(std::wstring path, bool realtime_pace = true, bool loop = false);
    ~WavFileAudioSource() override;

    bool open(std::string& error) override;
    void close() override;
    bool is_open() const noexcept override;
    uint32_t sample_rate() const noexcept override;
    std::string description() const override;
    std::string endpoint_name() const override;
    bool read_frames(std::vector<float>& out_stereo, uint32_t wait_ms) override;
    void flush() override;

private:
    struct Impl;
    std::wstring path_;
    bool realtime_pace_ = true;
    bool loop_ = false;
    std::unique_ptr<Impl> impl_;
};

// RAII wrapper for MMCSS "Pro Audio" thread priority on real-time audio loops.
class MmcssProAudioGuard {
public:
    MmcssProAudioGuard() noexcept;
    ~MmcssProAudioGuard();
    MmcssProAudioGuard(const MmcssProAudioGuard&) = delete;
    MmcssProAudioGuard& operator=(const MmcssProAudioGuard&) = delete;
    bool active() const noexcept { return handle_ != nullptr; }

private:
    void* handle_ = nullptr;
};

} // namespace whbt

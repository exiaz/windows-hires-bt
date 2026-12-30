#pragma once

#include "audio_capture.h"
#include "device_binding.h"
#include "device_prefs.h"
#include "service_engine.h"
#include "service_ipc.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace whbt {

enum class AudioFeedMode : uint8_t {
    Default = 0, // SimulatedTone when simulated==true, else None
    None = 1,
    SimulatedTone = 2,
    WasapiLoopback = 3,
    WavFile = 4,
};

struct ServiceHostOptions {
    std::wstring pipe_name = kDefaultIpcPipeName;
    std::wstring prefs_path;
    bool persist_prefs = true;
    bool simulated = false;
    bool start_ipc = true;
    bool start_background_loop = true;
    bool realtime_pacing = true;
    uint32_t sim_tick_ms = 10u;
    AudioFeedMode audio_mode = AudioFeedMode::Default;
    std::string audio_endpoint_match;
    std::wstring wav_path;
    bool wav_loop = false;
    bool allow_deferred_audio = false;
    std::function<a2dp::L2capLink::Time()> clock;
    std::function<bool(std::vector<binding::PnpDeviceRecord>&, std::string&)> device_enumerator;
    std::function<std::unique_ptr<AudioFeedSource>()> audio_source_factory;
};

// Owns ServiceEngine, DevicePrefsStore, ServiceIpcServer, device discovery,
// last-known-good persistence, power suspend/resume, and optional offline simulation.
class ServiceHost {
public:
    ServiceHost();
    ~ServiceHost();
    ServiceHost(const ServiceHost&) = delete;
    ServiceHost& operator=(const ServiceHost&) = delete;

    bool start(const ServiceHostOptions& options, std::string& error);
    void stop();
    bool running() const noexcept { return running_.load(); }

    // Deterministic single tick for unit tests (when start_background_loop == false).
    void step_once();
    // Feed real audio PCM directly into the active engine (for future P3 WASAPI/ACX bridge).
    size_t push_audio_pcm(const void* stereo_pcm, size_t frames, uint32_t sample_rate, PcmFormat format);

    void on_power_suspend();
    void on_power_resume();

    SessionSnapshot snapshot() const;
    std::string active_device_key() const;
    DevicePreferences active_device_prefs() const;

private:
    struct SimContext;
    struct TrackedDevice {
        std::string device_key;
        binding::PnpDeviceRecord record{};
        binding::BindingKind binding = binding::BindingKind::OtherOrUnknown;
    };

    void background_loop();
    void refresh_devices(bool force_attach);
    void attach_active_device_locked();
    void save_prefs_locked();
    void pump_sim_locked();
    void step_locked();
    IpcStatus handle_ipc(IpcCmd cmd, const std::vector<uint8_t>& req, std::vector<uint8_t>& resp);
    IpcStatus handle_sim_control_locked(IpcSimAction action);
    uint64_t uptime_ms_locked() const;
    TrackedDevice* find_device_locked(const std::string& key, size_t* out_index = nullptr);
    const TrackedDevice* find_device_locked(const std::string& key, size_t* out_index = nullptr) const;
    static bool find_live_bth_interface(const std::string& instance, std::wstring& out_path);

    mutable std::mutex mutex_;
    ServiceHostOptions options_{};
    std::function<a2dp::L2capLink::Time()> now_;
    std::chrono::steady_clock::time_point start_wall_{};
    DevicePrefsStore prefs_store_;
    std::vector<TrackedDevice> devices_;
    std::string active_key_;
    bool initial_codec_confirmed_ = false;
    bool rollback_attempted_ = false;
    a2dp::L2capLink::Time retry_audio_at_{};
    bool power_suspended_ = false;
    bool driver_attached_ = false;
    static constexpr unsigned kMaxOpenTries = 3;
    unsigned open_tries_ = 0; // Remaining automatic tries to open the A2DP link.

    std::unique_ptr<SimContext> sim_;
    std::unique_ptr<WinDeviceDriver> win_driver_;
    std::unique_ptr<ServiceEngine> engine_;
    std::unique_ptr<AudioFeedSource> audio_source_;
    std::string monitored_endpoint_name_;
    bool audio_feed_active_ = false;
    bool hfp_active_ = false;
    std::deque<CodecNotification> pending_notifications_;
    ServiceIpcServer ipc_;

    std::atomic<bool> running_{false};
    void* stop_event_ = nullptr;
    HANDLE media_wake_ = nullptr;
    std::thread loop_thread_;
    std::thread discovery_thread_;
};

} // namespace whbt

#include "service_host.h"

#include "pnp_probe_win.h"

extern "C" {
#include "sim_sink.h"
}

#include <windows.h>
#include <cfgmgr32.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace whbt {
namespace {

constexpr double kTwoPi = 6.28318530717958647692;

std::vector<binding::PnpDeviceRecord> make_simulated_devices() {
    std::vector<binding::PnpDeviceRecord> list;

    binding::PnpDeviceRecord target{};
    target.instance_id = "BTHENUM\\{0000110B-0000-1000-8000-00805F9B34FB}_LOCALMFG&0002\\SIM_WH950NB_01";
    target.container_id = "{11111111-2222-3333-4444-555555555501}";
    target.friendly_name = "WH950NB (Simulated)";
    target.service_name = binding::kProjectService;
    target.inf_name = "whbtbth.inf";
    target.hardware_ids = {"BTHENUM\\{0000110b-0000-1000-8000-00805f9b34fb}_LOCALMFG&0002"};
    target.present = true;
    list.push_back(std::move(target));

    binding::PnpDeviceRecord control{};
    control.instance_id = "BTHENUM\\{0000110B-0000-1000-8000-00805F9B34FB}_VID&00010075_PID&A012\\SIM_BUDS_02";
    control.container_id = "{11111111-2222-3333-4444-555555555502}";
    control.friendly_name = "Galaxy Buds Control (Simulated)";
    control.service_name = binding::kMicrosoftA2dpService;
    control.inf_name = binding::kMicrosoftA2dpInf;
    control.hardware_ids = {"BTHENUM\\{0000110b-0000-1000-8000-00805f9b34fb}_VID&00010075_PID&A012"};
    control.present = true;
    list.push_back(std::move(control));

    return list;
}

} // namespace

struct ServiceHost::SimContext {
    static constexpr UINT64 kOwner = 77u;
    static constexpr UINT64 kSession = 500u;

    OfflineDriver driver;
    OfflineServiceDriver adapter;
    sim_sink sink{};
    UINT16 next_sig_cid = 0x41u;
    UINT16 next_media_cid = 0x51u;
    bool radio_stall = false;
    bool inject_media_fail = false;
    bool emit_silence = false;
    uint32_t source_rate = 48000u;
    double phase_l = 0.0;
    double phase_r = 0.5;
    bool has_last_feed = false;
    a2dp::L2capLink::Time last_feed{};
    uint64_t feed_rem_ns = 0;

    SimContext()
        : driver({kOwner, kSession, 0, 0, 0, 0, 0}),
          adapter(driver, kOwner) {
        init_sink();
    }

    void init_sink() {
        sim_sink_init(&sink, [](void* ctx, const uint8_t* data, size_t size) {
            auto* self = static_cast<SimContext*>(ctx);
            return self->driver.receive_signal(data, size) ? 0 : -1;
        }, this);
        sink.delay_report = 1;
        sink.delay_100us = 1500;
    }

    void generate_chunk(std::vector<float>& out, size_t frames) {
        out.resize(frames * 2u);
        if (emit_silence) {
            std::fill(out.begin(), out.end(), 0.0f);
            return;
        }
        const double step_l = kTwoPi * 440.0 / static_cast<double>(source_rate);
        const double step_r = kTwoPi * 660.0 / static_cast<double>(source_rate);
        for (size_t i = 0; i < frames; ++i) {
            out[i * 2u] = 0.25f * static_cast<float>(std::sin(phase_l));
            out[i * 2u + 1u] = 0.25f * static_cast<float>(std::sin(phase_r));
            phase_l += step_l;
            phase_r += step_r;
            if (phase_l > kTwoPi) phase_l -= kTwoPi;
            if (phase_r > kTwoPi) phase_r -= kTwoPi;
        }
    }
};

ServiceHost::ServiceHost() = default;

ServiceHost::~ServiceHost() {
    stop();
}

bool ServiceHost::find_live_bth_interface(const std::string& instance, std::wstring& out_path) {
    out_path.clear();
    const int chars = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, instance.c_str(), -1, nullptr, 0);
    if (chars <= 1) return false;
    std::wstring id(static_cast<size_t>(chars), L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, instance.c_str(), -1, id.data(), chars)) return false;
    ULONG len = 0;
    GUID guid = WHBT_BTH_INTERFACE;
    if (CM_Get_Device_Interface_List_SizeW(&len, &guid, id.data(), CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS ||
        len <= 1u) {
        return false;
    }
    std::vector<wchar_t> list(len, L'\0');
    if (CM_Get_Device_Interface_ListW(&guid, id.data(), list.data(), len,
                                      CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS) {
        return false;
    }
    if (list[0] == L'\0' || list[wcslen(list.data()) + 1] != L'\0') return false;
    out_path.assign(list.data());
    return true;
}

bool ServiceHost::start(const ServiceHostOptions& options, std::string& error) {
    stop();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        options_ = options;
        if (options_.prefs_path.empty() && options_.persist_prefs) {
            options_.prefs_path = DevicePrefsStore::default_store_path();
        }
        now_ = options_.clock ? options_.clock : a2dp::L2capLink::Clock::now;
        start_wall_ = std::chrono::steady_clock::now();
        power_suspended_ = false;
        driver_attached_ = false;
        audio_feed_active_ = false;
        hfp_active_ = false;
        monitored_endpoint_name_.clear();
        pending_notifications_.clear();
        prefs_store_.clear();

        // Prepare configured audio feed source (WASAPI loopback, WAV file, or custom factory).
        const AudioFeedMode resolved_mode =
            (options_.audio_mode == AudioFeedMode::Default)
                ? (options_.simulated ? AudioFeedMode::SimulatedTone : AudioFeedMode::None)
                : options_.audio_mode;
        if (options_.audio_source_factory) {
            audio_source_ = options_.audio_source_factory();
        } else if (resolved_mode == AudioFeedMode::WasapiLoopback) {
            audio_source_ = std::make_unique<WasapiLoopbackSource>(options_.audio_endpoint_match);
        } else if (resolved_mode == AudioFeedMode::WavFile) {
            audio_source_ = std::make_unique<WavFileAudioSource>(
                options_.wav_path, options_.realtime_pacing, options_.wav_loop);
        }
        retry_audio_at_ = now_();
        if (audio_source_) {
            if (options_.allow_deferred_audio && resolved_mode == AudioFeedMode::WasapiLoopback &&
                options_.audio_endpoint_match.empty()) {
                // Open on the capture thread so a service start before sign-in can recover.
                monitored_endpoint_name_ = "Waiting for Windows audio output";
            } else if (!audio_source_->open(error)) {
                audio_source_.reset();
                return false;
            } else {
                audio_feed_active_ = true;
                monitored_endpoint_name_ = audio_source_->endpoint_name();
                hfp_active_ = audio_source_->is_hfp_active();
            }
        } else if (resolved_mode == AudioFeedMode::SimulatedTone) {
            audio_feed_active_ = true;
            monitored_endpoint_name_ = "Simulated Stereo Tone";
        }

        if (options_.persist_prefs && !options_.prefs_path.empty()) {
            std::string load_err;
            (void)prefs_store_.load_file(options_.prefs_path, load_err);
        }

        devices_.clear();
        active_key_.clear();
        media_wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!media_wake_) {
            error = "Failed creating media completion event";
            return false;
        }
    }
    refresh_devices(true);

    HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ev) {
        error = "Failed creating ServiceHost stop event";
        return false;
    }
    stop_event_ = ev;
    running_.store(true);

    if (options_.start_ipc) {
        const bool ok = ipc_.start(
            options_.pipe_name,
            [this](IpcCmd cmd, const std::vector<uint8_t>& req, std::vector<uint8_t>& resp) {
                return handle_ipc(cmd, req, resp);
            },
            error);
        if (!ok) {
            running_.store(false);
            CloseHandle(ev);
            stop_event_ = nullptr;
            return false;
        }
    }

    if (options_.start_background_loop) {
        loop_thread_ = std::thread([this] { background_loop(); });
        if (!options_.simulated) {
            discovery_thread_ = std::thread([this] {
                while (WaitForSingleObject(stop_event_, 2000) == WAIT_TIMEOUT) refresh_devices(false);
            });
        }
    }
    return true;
}

void ServiceHost::stop() {
    ipc_.stop();
    if (running_.exchange(false)) {
        if (stop_event_) SetEvent(static_cast<HANDLE>(stop_event_));
        if (loop_thread_.joinable()) loop_thread_.join();
        if (discovery_thread_.joinable()) discovery_thread_.join();
    }
    if (stop_event_) {
        CloseHandle(static_cast<HANDLE>(stop_event_));
        stop_event_ = nullptr;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (audio_source_) {
        audio_source_->close();
        audio_source_.reset();
    }
    audio_feed_active_ = false;
    hfp_active_ = false;
    if (engine_) {
        engine_->detach();
        engine_.reset();
    }
    if (win_driver_) {
        win_driver_->close();
        win_driver_.reset();
    }
    sim_.reset();
    driver_attached_ = false;
    if (media_wake_) {
        CloseHandle(media_wake_);
        media_wake_ = nullptr;
    }
}

void ServiceHost::refresh_devices(bool force_attach) {
    // Enumerate outside the audio mutex. A transient PnP error is not an empty list.
    std::vector<binding::PnpDeviceRecord> raw;
    std::string enum_err;
    if (options_.device_enumerator) {
        if (!options_.device_enumerator(raw, enum_err)) return;
    } else if (options_.simulated) {
        raw = make_simulated_devices();
    } else {
        if (!binding::enumerate_a2dp_sinks_readonly(raw, enum_err)) return;
        binding::mark_connected_sinks(raw);
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (power_suspended_) return;
    const auto* prior = find_device_locked(active_key_);
    const auto old_binding = prior ? prior->binding : binding::BindingKind::OtherOrUnknown;
    const bool was_present = prior && prior->record.present;
    const bool was_connected = prior && prior->record.connected;
    devices_.clear();
    devices_.reserve((std::min)(raw.size(), kIpcMaxDevices));
    for (const auto& r : raw) {
        if (devices_.size() >= kIpcMaxDevices) break;
        TrackedDevice td{};
        td.device_key = make_device_key(r.instance_id, r.container_id);
        td.record = r;
        td.binding = binding::classify_binding(r, binding::kProjectService);
        if (td.binding != binding::BindingKind::CustomDriver) {
            const auto bth_kind = binding::classify_binding(r, binding::kBthDriverService);
            if (bth_kind == binding::BindingKind::CustomDriver) {
                td.binding = binding::BindingKind::CustomDriver;
            }
        }
        devices_.push_back(std::move(td));
    }
    auto* selected = find_device_locked(active_key_);
    if (!selected) {
        force_attach = force_attach || !active_key_.empty() || !devices_.empty();
        active_key_.clear();
        for (auto& d : devices_) {
            if (!selected || (!selected->record.present && d.record.present) ||
                (d.record.present && d.binding == binding::BindingKind::CustomDriver)) selected = &d;
            if (selected->record.present && selected->binding == binding::BindingKind::CustomDriver) break;
        }
        if (selected) active_key_ = selected->device_key;
    }
    const bool connected = selected && selected->record.connected;
    force_attach = force_attach || (selected && (selected->binding != old_binding ||
        selected->record.present != was_present));
    // Windows or the headset can bring up the link without A2DP, so open A2DP when the link appears.
    // Do not page a headset that left: it can be in use with another device.
    if (force_attach || connected != was_connected) open_tries_ = force_attach || connected ? kMaxOpenTries : 0u;
    if (force_attach || (!driver_attached_ && open_tries_ && selected && selected->record.present &&
        selected->binding == binding::BindingKind::CustomDriver)) {
        attach_active_device_locked();
    } else if (connected && !was_connected && driver_attached_ && !sim_) {
        (void)engine_->open_signal();
    }
}

ServiceHost::TrackedDevice* ServiceHost::find_device_locked(const std::string& key, size_t* out_index) {
    for (size_t i = 0; i < devices_.size(); ++i) {
        if (devices_[i].device_key == key) {
            if (out_index) *out_index = i;
            return &devices_[i];
        }
    }
    return nullptr;
}

const ServiceHost::TrackedDevice* ServiceHost::find_device_locked(const std::string& key, size_t* out_index) const {
    for (size_t i = 0; i < devices_.size(); ++i) {
        if (devices_[i].device_key == key) {
            if (out_index) *out_index = i;
            return &devices_[i];
        }
    }
    return nullptr;
}

void ServiceHost::save_prefs_locked() {
    if (!options_.persist_prefs || options_.prefs_path.empty()) return;
    std::string err;
    (void)prefs_store_.save_file(options_.prefs_path, err);
}

void ServiceHost::attach_active_device_locked() {
    pending_notifications_.clear();
    if (engine_) {
        engine_->detach();
        engine_.reset();
    }
    if (win_driver_) {
        win_driver_->close();
        win_driver_.reset();
    }
    sim_.reset();
    driver_attached_ = false;
    initial_codec_confirmed_ = false;
    rollback_attempted_ = false;

    const auto* dev = find_device_locked(active_key_);
    const DevicePreferences prefs = dev ? prefs_store_.get_or_default(dev->device_key) : DevicePreferences{};
    const EngineConfig cfg = DevicePrefsStore::to_engine_config(prefs, options_.realtime_pacing);
    engine_ = std::make_unique<ServiceEngine>(cfg, now_);
    engine_->set_profile(prefs.profile);

    if (!dev || power_suspended_ || dev->binding != binding::BindingKind::CustomDriver || !dev->record.present) {
        return;
    }

    if (options_.simulated) {
        sim_ = std::make_unique<SimContext>();
        driver_attached_ = engine_->attach(sim_->adapter, true);
        return;
    }

    std::wstring iface_path;
    if (find_live_bth_interface(dev->record.instance_id, iface_path)) {
        auto drv = std::make_unique<WinDeviceDriver>(media_wake_);
        if (drv->open(iface_path) && engine_->attach(*drv, true)) {
            win_driver_ = std::move(drv);
            driver_attached_ = true;
            if (open_tries_) --open_tries_;
        }
    }
}

void ServiceHost::pump_sim_locked() {
    if (!sim_ || !engine_ || !driver_attached_) return;

    if (sim_->driver.consume_open_signal_request()) {
        (void)sim_->driver.open_signal_channel(sim_->next_sig_cid++, 672u);
    }
    if (sim_->driver.consume_open_media_request()) {
        (void)sim_->driver.open_media_channel(sim_->next_media_cid++, 679u);
    }
    Buffer sdu;
    while (sim_->driver.take_signal(sdu)) {
        sim_sink_on_signal(&sim_->sink, sdu.data(), sdu.size());
    }
    if (!sim_->radio_stall && !sim_->driver.pending_data().empty()) {
        WHBT_STATUS st{};
        if (sim_->adapter.query(st) == WhbtOk && st.pending_token) {
            const bool ok = !sim_->inject_media_fail;
            (void)sim_->driver.post(SimContext::kSession, st.pending_token, ok);
            if (options_.realtime_pacing && options_.start_background_loop) SetEvent(media_wake_);
        }
    }

    // Feed synthetic stereo audio ONLY when no external AudioFeedSource (WASAPI/WAV) is active
    // and AudioFeedMode allows SimulatedTone.
    const bool use_sim_tone =
        !audio_source_ &&
        (options_.audio_mode == AudioFeedMode::Default || options_.audio_mode == AudioFeedMode::SimulatedTone);
    if (!use_sim_tone) return;

    // Feed synthetic stereo audio matching elapsed clock time (like a live WASAPI endpoint).
    const auto st = engine_->link().session().state();
    if (st == AVDTP_SRC_STREAMING || (st == AVDTP_SRC_OPEN && !sim_->emit_silence)) {
        size_t chunk_frames = static_cast<size_t>(
            (static_cast<uint64_t>(sim_->source_rate) * (std::max)(options_.sim_tick_ms, uint32_t{5})) / 1000ull);
        if (options_.realtime_pacing) {
            const auto now = now_();
            if (!sim_->has_last_feed) {
                sim_->has_last_feed = true;
                sim_->last_feed = now;
                chunk_frames = static_cast<size_t>((static_cast<uint64_t>(sim_->source_rate) * 10ull) / 1000ull);
            } else if (now > sim_->last_feed) {
                const uint64_t elapsed_ns = static_cast<uint64_t>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(now - sim_->last_feed).count());
                sim_->last_feed = now;
                const uint64_t total_ns = (std::min)(elapsed_ns, uint64_t{40000000}) + sim_->feed_rem_ns;
                const uint64_t frames = (total_ns * sim_->source_rate) / 1000000000ull;
                sim_->feed_rem_ns = total_ns - (frames * 1000000000ull) / sim_->source_rate;
                chunk_frames = static_cast<size_t>(frames);
            } else {
                chunk_frames = 0u;
            }
        }
        if (chunk_frames > 0u) {
            std::vector<float> audio;
            sim_->generate_chunk(audio, chunk_frames);
            (void)engine_->push_pcm_ex(audio.data(), chunk_frames, sim_->source_rate, PcmFormat::F32LE);
        }
    } else {
        sim_->has_last_feed = false;
        sim_->feed_rem_ns = 0;
    }
}

void ServiceHost::step_locked() {
    if (!engine_ || power_suspended_) return;

    if (audio_source_ && options_.audio_mode == AudioFeedMode::WasapiLoopback &&
        !audio_feed_active_ && now_() >= retry_audio_at_) {
        std::string error;
        if (audio_source_->open(error)) {
            audio_feed_active_ = true;
            monitored_endpoint_name_ = audio_source_->endpoint_name();
            hfp_active_ = audio_source_->is_hfp_active();
        } else {
            retry_audio_at_ = now_() + std::chrono::seconds(2);
        }
    }
    if (driver_attached_) {
        if (audio_source_ && audio_source_->is_open()) {
            // Always empty the loopback buffer. Old audio must not flood the stream start.
            const auto st = engine_->link().session().state();
            if (options_.audio_mode == AudioFeedMode::WasapiLoopback ||
                st == AVDTP_SRC_STREAMING || st == AVDTP_SRC_OPEN) {
                std::vector<float> captured;
                if (audio_source_->read_frames(captured, 0u)) {
                    monitored_endpoint_name_ = audio_source_->endpoint_name();
                    hfp_active_ = audio_source_->is_hfp_active();
                    const size_t frames = captured.size() / 2u;
                    if (frames > 0u) {
                        (void)engine_->push_pcm_ex(
                            captured.data(), frames, audio_source_->sample_rate(), PcmFormat::F32LE);
                    }
                } else {
                    audio_feed_active_ = false;
                    if (options_.audio_mode == AudioFeedMode::WasapiLoopback) {
                        audio_source_->close();
                        retry_audio_at_ = now_() + std::chrono::seconds(2);
                        monitored_endpoint_name_ = "Waiting for Windows audio output";
                        hfp_active_ = false;
                    }
                }
            }
        }
        if (!engine_->step()) {
            driver_attached_ = false;
            engine_->detach();
            win_driver_.reset();
        }
        if (options_.simulated) {
            pump_sim_locked();
        }
    }

    // Drain deduplicated codec notifications into host queue (bounded to 16).
    CodecNotification notif{};
    while (engine_->take_notification(notif)) {
        if (pending_notifications_.size() >= 16u) pending_notifications_.pop_front();
        pending_notifications_.push_back(std::move(notif));
    }

    // Record initial last-known-good once streaming is first confirmed for a device.
    // Subsequent SetPreferences calls snapshot the prior confirmed config before switching.
    const auto& snap = engine_->snapshot();
    if (snap.active_codec != A2DP_SEL_NONE && !active_key_.empty() &&
        !initial_codec_confirmed_ &&
        snap.fallback_reason.empty()) {
        const auto existing = prefs_store_.get_or_default(active_key_);
        if (!existing.has_last_good) {
            const auto active_prefs = engine_->link().session().negotiated_preferences();
            if (prefs_store_.record_last_good(active_key_, active_prefs)) {
                save_prefs_locked();
            }
        }
        initial_codec_confirmed_ = true;
    }

    // Automatic rollback to last_good if a renegotiation lands in AVDTP_SRC_FAILED.
    if (!rollback_attempted_ && driver_attached_ && engine_->link().session().state() == AVDTP_SRC_FAILED &&
        !active_key_.empty()) {
        DevicePreferences rolled{};
        if (prefs_store_.rollback_to_last_good(active_key_, rolled)) {
            rollback_attempted_ = true;
            save_prefs_locked();
            engine_->set_codec_preferences(rolled.codec, true);
        }
    }
}

void ServiceHost::step_once() {
    std::lock_guard<std::mutex> lock(mutex_);
    step_locked();
}

size_t ServiceHost::push_audio_pcm(const void* stereo_pcm, size_t frames,
                                   uint32_t sample_rate, PcmFormat format) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!engine_ || !driver_attached_ || power_suspended_) return 0u;
    return engine_->push_pcm_ex(stereo_pcm, frames, sample_rate, format);
}

void ServiceHost::on_power_suspend() {
    std::lock_guard<std::mutex> lock(mutex_);
    power_suspended_ = true;
    if (audio_source_) {
        audio_source_->flush();
    }
    if (engine_) {
        engine_->on_device_removed();
        engine_->detach();
    }
    if (win_driver_) {
        win_driver_->close();
        win_driver_.reset();
    }
    sim_.reset();
    driver_attached_ = false;
}

void ServiceHost::on_power_resume() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!power_suspended_) return;
        power_suspended_ = false;
    }
    refresh_devices(true);
}

SessionSnapshot ServiceHost::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return engine_ ? engine_->snapshot() : SessionSnapshot{};
}

std::string ServiceHost::active_device_key() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return active_key_;
}

DevicePreferences ServiceHost::active_device_prefs() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return active_key_.empty() ? DevicePreferences{} : prefs_store_.get_or_default(active_key_);
}

uint64_t ServiceHost::uptime_ms_locked() const {
    const auto elapsed = std::chrono::steady_clock::now() - start_wall_;
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
}

void ServiceHost::background_loop() {
    MmcssProAudioGuard mmcss;
    HANDLE stop_ev = static_cast<HANDLE>(stop_event_);
    const auto tick = std::chrono::milliseconds((std::max)(options_.sim_tick_ms, uint32_t{5}));
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    HANDLE waits[] = {stop_ev, media_wake_, timer};
    while (running_.load()) {
        auto delay = std::chrono::duration_cast<std::chrono::microseconds>(tick);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            step_locked();
            if (driver_attached_ && options_.realtime_pacing) {
                const auto deadline = engine_->next_deadline();
                const auto now = now_();
                if (deadline < now + tick) {
                    delay = (std::max)(std::chrono::microseconds(1000),
                        std::chrono::duration_cast<std::chrono::microseconds>(deadline - now));
                }
            }
        }
        LARGE_INTEGER due{};
        due.QuadPart = -10 * delay.count();
        const bool armed = timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
        const auto timeout = armed ? INFINITE : static_cast<DWORD>(delay.count() / 1000);
        if (WaitForMultipleObjects(armed ? 3u : 2u, waits, FALSE, timeout) == WAIT_OBJECT_0) break;
    }
    if (timer) CloseHandle(timer);
    std::lock_guard<std::mutex> lock(mutex_);
    if (audio_source_ && options_.audio_mode == AudioFeedMode::WasapiLoopback &&
        options_.allow_deferred_audio && options_.audio_endpoint_match.empty()) {
        audio_source_->close();
    }
}

IpcStatus ServiceHost::handle_sim_control_locked(IpcSimAction action) {
    if (!options_.simulated || !sim_ || !engine_) return IpcStatus::Denied;
    switch (action) {
        case IpcSimAction::TriggerLdacReject:
            sim_->sink.reject_ldac = 1;
            return IpcStatus::Ok;
        case IpcSimAction::ClearLdacReject:
            sim_->sink.reject_ldac = 0;
            return IpcStatus::Ok;
        case IpcSimAction::TriggerCongestionFallback:
            sim_->inject_media_fail = true;
            return IpcStatus::Ok;
        case IpcSimAction::ToggleRadioStall:
            sim_->radio_stall = !sim_->radio_stall;
            return IpcStatus::Ok;
        case IpcSimAction::DisconnectSink:
            sim_->adapter.simulate_removal();
            engine_->on_device_removed();
            driver_attached_ = false;
            return IpcStatus::Ok;
        case IpcSimAction::ReconnectSink:
            attach_active_device_locked();
            return IpcStatus::Ok;
        case IpcSimAction::SetSourceRate44:
            sim_->source_rate = 44100u;
            return IpcStatus::Ok;
        case IpcSimAction::SetSourceRate48:
            sim_->source_rate = 48000u;
            return IpcStatus::Ok;
        case IpcSimAction::SetSourceRate96:
            sim_->source_rate = 96000u;
            return IpcStatus::Ok;
        case IpcSimAction::ToggleSilence:
            sim_->emit_silence = !sim_->emit_silence;
            return IpcStatus::Ok;
        default:
            return IpcStatus::InvalidRequest;
    }
}

IpcStatus ServiceHost::handle_ipc(IpcCmd cmd, const std::vector<uint8_t>& req, std::vector<uint8_t>& resp) {
    std::lock_guard<std::mutex> lock(mutex_);

    switch (cmd) {
        case IpcCmd::Ping: {
            IpcPingResp r{};
            r.protocol_version = kIpcVersion;
            r.flags = (options_.simulated ? 1u : 0u) |
                      (!active_key_.empty() ? 2u : 0u) |
                      (driver_attached_ ? 4u : 0u);
            r.uptime_ms = uptime_ms_locked();
            resp.resize(sizeof(r));
            std::memcpy(resp.data(), &r, sizeof(r));
            return IpcStatus::Ok;
        }

        case IpcCmd::ListDevices: {
            IpcDeviceListResp r{};
            r.count = static_cast<uint32_t>((std::min)(devices_.size(), kIpcMaxDevices));
            r.active_index = 0xFFFFFFFFu;
            for (uint32_t i = 0; i < r.count; ++i) {
                const auto& td = devices_[i];
                const auto prefs = prefs_store_.get_or_default(td.device_key);
                auto& e = r.entries[i];
                copy_fixed_str(e.device_key, sizeof(e.device_key), td.device_key);
                copy_fixed_str(e.display_name, sizeof(e.display_name), td.record.friendly_name);
                e.binding_kind = static_cast<uint8_t>(td.binding);
                e.present = td.record.present ? 1u : 0u;
                e.is_active = (td.device_key == active_key_) ? 1u : 0u;
                if (e.is_active) r.active_index = i;
                e.has_saved_prefs = prefs_store_.has(td.device_key) ? 1u : 0u;
                e.profile = static_cast<uint8_t>(prefs.profile);
                e.allow_ldac = prefs.codec.allow_ldac ? 1u : 0u;
                e.enable_abr = prefs.codec.enable_abr ? 1u : 0u;
                e.has_last_good = prefs.has_last_good ? 1u : 0u;
                e.ldac_pref_rate = prefs.codec.ldac_pref_rate;
                e.ldac_quality = static_cast<uint8_t>(prefs.codec.ldac_quality);
                e.sbc_cm_mask = prefs.codec.sbc_cm_mask;
                e.sbc_max_bitpool = prefs.codec.sbc_max_bitpool;
            }
            resp.resize(sizeof(r));
            std::memcpy(resp.data(), &r, sizeof(r));
            return IpcStatus::Ok;
        }

        case IpcCmd::GetStatus: {
            IpcStatusResp r{};
            const auto snap = engine_ ? engine_->snapshot() : SessionSnapshot{};
            const auto* dev = find_device_locked(active_key_);
            const auto prefs = dev ? prefs_store_.get_or_default(dev->device_key) : DevicePreferences{};

            r.session_id = snap.session_id;
            r.snapshot_seq = snap.snapshot_seq;
            r.uptime_ms = uptime_ms_locked();
            r.flags = (options_.simulated ? 1u : 0u) |
                      (snap.resampling_active ? 2u : 0u) |
                      (snap.pending_renegotiation ? 4u : 0u) |
                      (snap.idle_suspended ? 8u : 0u) |
                      (snap.abr_enabled ? 16u : 0u) |
                      (prefs.has_last_good ? 32u : 0u) |
                      (hfp_active_ ? 64u : 0u) |
                      (audio_feed_active_ ? 128u : 0u);
            r.state = static_cast<uint8_t>(snap.state);
            r.profile = static_cast<uint8_t>(snap.profile);
            r.requested_codec = static_cast<uint8_t>(snap.requested_codec);
            r.active_codec = static_cast<uint8_t>(snap.active_codec);
            r.binding_kind = dev ? static_cast<uint8_t>(dev->binding) : static_cast<uint8_t>(binding::BindingKind::OtherOrUnknown);
            r.source_format = static_cast<uint8_t>(snap.source_format);
            r.active_sbc_bitpool = snap.active_sbc_bitpool;
            r.active_sbc_channel_mode = snap.active_sbc_channel_mode;
            r.active_ldac_eqmid = snap.active_ldac_eqmid;
            r.sample_rate = snap.sample_rate;
            r.source_sample_rate = snap.source_sample_rate;
            r.target_bitrate_kbps = snap.target_bitrate_kbps;

            r.peer_discovered = snap.peer_caps.discovered ? 1u : 0u;
            r.peer_supports_ldac = snap.peer_caps.supports_ldac ? 1u : 0u;
            r.peer_ldac_freq_mask = snap.peer_caps.ldac_freq_mask;
            r.peer_ldac_cm_mask = snap.peer_caps.ldac_cm_mask;
            r.peer_supports_sbc = snap.peer_caps.supports_sbc ? 1u : 0u;
            r.peer_sbc_freq_mask = snap.peer_caps.sbc_freq_mask;
            r.peer_sbc_cm_mask = snap.peer_caps.sbc_cm_mask;
            r.peer_sbc_min_bitpool = snap.peer_caps.sbc_min_bitpool;
            r.peer_sbc_max_bitpool = snap.peer_caps.sbc_max_bitpool;
            r.peer_supports_aac = snap.peer_caps.supports_aac ? 1u : 0u;
            r.peer_supports_delay_reporting = snap.peer_caps.supports_delay_reporting ? 1u : 0u;
            r.peer_delay_100us = snap.peer_caps.delay_100us;

            r.tx_submitted = snap.tx_stats.submitted;
            r.tx_completed = snap.tx_stats.completed;
            r.tx_failed = snap.tx_stats.failed;
            r.tx_cancelled = snap.tx_stats.cancelled;
            r.tx_dropped = snap.tx_stats.dropped;
            r.bitrate_change_count = snap.bitrate_change_count;
            r.pcm_underruns = snap.pcm_underruns;
            r.pcm_overruns = snap.pcm_overruns;
            r.pacer_stall_clamps = snap.pacer_stall_clamps;

            if (dev) {
                copy_fixed_str(r.device_key, sizeof(r.device_key), dev->device_key);
                copy_fixed_str(r.device_name, sizeof(r.device_name), dev->record.friendly_name);
            }
            copy_fixed_str(r.fallback_reason, sizeof(r.fallback_reason), snap.fallback_reason);
            copy_fixed_str(r.monitored_endpoint, sizeof(r.monitored_endpoint), monitored_endpoint_name_);

            resp.resize(sizeof(r));
            std::memcpy(resp.data(), &r, sizeof(r));
            return IpcStatus::Ok;
        }

        case IpcCmd::SelectDevice: {
            if (req.size() != sizeof(IpcDeviceKeyReq)) return IpcStatus::InvalidRequest;
            IpcDeviceKeyReq q{};
            std::memcpy(&q, req.data(), sizeof(q));
            const std::string key = read_fixed_str(q.device_key, sizeof(q.device_key));
            if (!find_device_locked(key)) return IpcStatus::NotFound;
            if (key != active_key_) {
                active_key_ = key;
                open_tries_ = kMaxOpenTries;
                attach_active_device_locked();
            }
            return IpcStatus::Ok;
        }

        case IpcCmd::SetProfile: {
            if (req.size() != sizeof(IpcSetProfileReq)) return IpcStatus::InvalidRequest;
            IpcSetProfileReq q{};
            std::memcpy(&q, req.data(), sizeof(q));
            if (q.profile > 1u) return IpcStatus::InvalidRequest;
            std::string key = read_fixed_str(q.device_key, sizeof(q.device_key));
            if (key.empty()) key = active_key_;
            if (!find_device_locked(key)) return IpcStatus::NotFound;

            DevicePreferences p = prefs_store_.get_or_default(key);
            p.profile = (q.profile == 1u) ? ListeningProfile::LowLatency : ListeningProfile::HighQuality;
            if (!prefs_store_.set(key, p)) return IpcStatus::Failed;
            save_prefs_locked();
            if (key == active_key_ && engine_) {
                engine_->set_profile(p.profile);
            }
            return IpcStatus::Ok;
        }

        case IpcCmd::SetPreferences: {
            if (req.size() != sizeof(IpcSetPreferencesReq)) return IpcStatus::InvalidRequest;
            IpcSetPreferencesReq q{};
            std::memcpy(&q, req.data(), sizeof(q));
            if (q.ldac_quality > 2u || q.ldac_abr_max_quality > 2u || q.ldac_sample_format > 3u) {
                return IpcStatus::InvalidRequest;
            }
            if (q.ldac_pref_rate != 0u && !ldac::LdacStream::is_valid_sample_rate(q.ldac_pref_rate)) {
                return IpcStatus::InvalidRequest;
            }
            if (q.sbc_pref_rate != 0u && !sbc::SbcStream::is_valid_sample_rate(q.sbc_pref_rate)) {
                return IpcStatus::InvalidRequest;
            }
            std::string key = read_fixed_str(q.device_key, sizeof(q.device_key));
            if (key.empty()) key = active_key_;
            if (!find_device_locked(key)) return IpcStatus::NotFound;

            // Snapshot the currently confirmed working codec config as last_good before switching.
            if (key == active_key_ && engine_ &&
                engine_->snapshot().active_codec != A2DP_SEL_NONE &&
                engine_->snapshot().fallback_reason.empty()) {
                (void)prefs_store_.record_last_good(key, engine_->link().session().negotiated_preferences());
            }

            DevicePreferences p = prefs_store_.get_or_default(key);
            p.codec.allow_ldac = (q.allow_ldac != 0u);
            p.codec.ldac_quality = static_cast<ldac::Quality>(q.ldac_quality);
            p.codec.ldac_abr_max_quality = static_cast<ldac::Quality>(q.ldac_abr_max_quality);
            p.codec.enable_abr = (q.enable_abr != 0u);
            p.codec.ldac_sample_format = static_cast<ldac::SampleFormat>(q.ldac_sample_format);
            if (q.sbc_cm_mask != 0u) p.codec.sbc_cm_mask = q.sbc_cm_mask;
            if (q.sbc_max_bitpool >= sbc::kMinBitpool && q.sbc_max_bitpool <= sbc::kMaxBitpool) {
                p.codec.sbc_max_bitpool = q.sbc_max_bitpool;
            }
            p.codec.ldac_pref_rate = q.ldac_pref_rate;
            p.codec.sbc_pref_rate = q.sbc_pref_rate;
            p.idle_suspend_ms = q.idle_suspend_ms;

            if (!prefs_store_.set(key, p)) return IpcStatus::Failed;
            save_prefs_locked();
            if (key == active_key_ && engine_) {
                rollback_attempted_ = false;
                if (sim_) sim_->inject_media_fail = false;
                engine_->set_codec_preferences(p.codec, q.renegotiate_now != 0u);
            }
            return IpcStatus::Ok;
        }

        case IpcCmd::SetLdacQuality: {
            if (req.size() != sizeof(IpcSetQualityReq)) return IpcStatus::InvalidRequest;
            IpcSetQualityReq q{};
            std::memcpy(&q, req.data(), sizeof(q));
            if (q.quality > 2u) return IpcStatus::InvalidRequest;
            std::string key = read_fixed_str(q.device_key, sizeof(q.device_key));
            if (key.empty()) key = active_key_;
            if (!find_device_locked(key)) return IpcStatus::NotFound;

            DevicePreferences p = prefs_store_.get_or_default(key);
            p.codec.ldac_quality = static_cast<ldac::Quality>(q.quality);
            (void)prefs_store_.set(key, p);
            save_prefs_locked();
            if (key == active_key_ && engine_) {
                (void)engine_->set_ldac_quality(p.codec.ldac_quality);
            }
            return IpcStatus::Ok;
        }

        case IpcCmd::Reconnect: {
            if (req.size() != sizeof(IpcDeviceKeyReq)) return IpcStatus::InvalidRequest;
            IpcDeviceKeyReq q{};
            std::memcpy(&q, req.data(), sizeof(q));
            std::string key = read_fixed_str(q.device_key, sizeof(q.device_key));
            if (key.empty()) key = active_key_;
            if (!find_device_locked(key)) return IpcStatus::NotFound;
            if (key != active_key_ || !engine_ || power_suspended_) return IpcStatus::NotReady;
            if (!driver_attached_) {
                open_tries_ = kMaxOpenTries;
                attach_active_device_locked();
                return driver_attached_ ? IpcStatus::Ok : IpcStatus::NotReady;
            }
            if (engine_->snapshot().state == ConnectionState::Disconnected)
                return engine_->open_signal() ? IpcStatus::Ok : IpcStatus::NotReady;
            return engine_->request_renegotiation() ? IpcStatus::Ok : IpcStatus::NotReady;
        }

        case IpcCmd::RollbackLastGood: {
            if (req.size() != sizeof(IpcDeviceKeyReq)) return IpcStatus::InvalidRequest;
            IpcDeviceKeyReq q{};
            std::memcpy(&q, req.data(), sizeof(q));
            std::string key = read_fixed_str(q.device_key, sizeof(q.device_key));
            if (key.empty()) key = active_key_;
            if (!find_device_locked(key)) return IpcStatus::NotFound;

            DevicePreferences rolled{};
            if (!prefs_store_.rollback_to_last_good(key, rolled)) return IpcStatus::NotFound;
            save_prefs_locked();
            if (key == active_key_ && engine_) {
                rollback_attempted_ = true;
                if (sim_) sim_->inject_media_fail = false;
                engine_->set_codec_preferences(rolled.codec, true);
            }
            return IpcStatus::Ok;
        }

        case IpcCmd::PollNotification: {
            IpcNotificationResp r{};
            if (!pending_notifications_.empty()) {
                const auto n = std::move(pending_notifications_.front());
                pending_notifications_.pop_front();
                r.has_notification = 1u;
                r.previous_codec = static_cast<uint8_t>(n.previous_codec);
                r.new_codec = static_cast<uint8_t>(n.new_codec);
                r.session_id = n.session_id;
                const auto* dev = find_device_locked(active_key_);
                if (dev) copy_fixed_str(r.device_name, sizeof(r.device_name), dev->record.friendly_name);
                copy_fixed_str(r.reason, sizeof(r.reason), n.reason);
            }
            resp.resize(sizeof(r));
            std::memcpy(resp.data(), &r, sizeof(r));
            return IpcStatus::Ok;
        }

        case IpcCmd::GetDiagnostics: {
            size_t alias_idx = 0u;
            const auto* dev = find_device_locked(active_key_, &alias_idx);
            const auto snap = engine_ ? engine_->snapshot() : SessionSnapshot{};
            const auto kind = dev ? dev->binding : binding::BindingKind::OtherOrUnknown;
            const std::string text = format_redacted_diagnostics(
                dev ? (alias_idx + 1u) : 0u, kind, snap, options_.simulated, uptime_ms_locked());
            resp.assign(text.begin(), text.end());
            return IpcStatus::Ok;
        }

        case IpcCmd::SimControl: {
            if (req.size() != sizeof(IpcSimControlReq)) return IpcStatus::InvalidRequest;
            IpcSimControlReq q{};
            std::memcpy(&q, req.data(), sizeof(q));
            return handle_sim_control_locked(static_cast<IpcSimAction>(q.action));
        }

        default:
            return IpcStatus::UnknownCommand;
    }
}

} // namespace whbt

#pragma once

#include "device_binding.h"
#include "service_engine.h"

#include <cstdint>
#include <map>
#include <string>

namespace whbt {

// Stable identity hash derived from normalized PnP InstanceId + ContainerId,
// never from mutable display name.
std::string make_device_key(const std::string& instance_id, const std::string& container_id);
uint64_t hash_device_key(const std::string& device_key) noexcept;

struct DevicePreferences {
    ListeningProfile profile = ListeningProfile::HighQuality;
    a2dp::CodecPreferences codec = EngineConfig::realtime_a2dp().codec;
    uint32_t idle_suspend_ms = 5000;
    uint32_t fallback_abort_threshold = 2;

    bool has_last_good = false;
    a2dp::CodecPreferences last_good_codec{};
};

// Persistent per-device preference store with strict validation and atomic file writes.
class DevicePrefsStore {
public:
    static constexpr uint32_t kSchemaVersion = 1;
    static constexpr size_t kMaxDevices = 64;

    DevicePreferences get_or_default(const std::string& device_key) const;
    bool has(const std::string& device_key) const;
    bool set(const std::string& device_key, const DevicePreferences& prefs);
    bool record_last_good(const std::string& device_key, const a2dp::CodecPreferences& active_codec);
    bool rollback_to_last_good(const std::string& device_key, DevicePreferences& out_prefs);
    bool erase(const std::string& device_key);
    void clear();
    size_t size() const noexcept { return entries_.size(); }

    std::string serialize() const;
    bool parse(const std::string& text, std::string& error);
    bool load_file(const std::wstring& path, std::string& error);
    bool save_file(const std::wstring& path, std::string& error) const;

    static EngineConfig to_engine_config(const DevicePreferences& prefs, bool realtime_pacing = true);
    static std::wstring default_store_path();

private:
    std::map<std::string, DevicePreferences> entries_;
};

// Scrubs raw Bluetooth addresses, PnP instance IDs, and GUIDs from diagnostic text.
std::string redact_sensitive_tokens(const std::string& text);

// Formats a copy-safe diagnostic summary matching DESIGN.md / ARCHITECTURE.md privacy rules.
std::string format_redacted_diagnostics(
    size_t device_alias_index,
    binding::BindingKind binding_kind,
    const SessionSnapshot& snapshot,
    bool simulated_transport,
    uint64_t uptime_ms);

} // namespace whbt

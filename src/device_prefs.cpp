#include "device_prefs.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace whbt {
namespace {

uint64_t fnv1a_64(const std::string& s) noexcept {
    uint64_t h = 14695981039346656037ull;
    for (unsigned char c : s) {
        h ^= static_cast<uint64_t>(c);
        h *= 1099511628211ull;
    }
    return h;
}

std::string hex_u64(uint64_t v) {
    char buf[17];
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(v));
    return std::string(buf);
}

bool is_valid_key(const std::string& key) noexcept {
    if (key.empty() || key.size() > 64u) return false;
    for (unsigned char c : key) {
        if (!std::isalnum(c) && c != '_' && c != '-') return false;
    }
    return true;
}

bool parse_u32(const std::string& s, uint32_t& out) noexcept {
    if (s.empty() || s.size() > 10u) return false;
    uint64_t val = 0;
    for (unsigned char c : s) {
        if (!std::isdigit(c)) return false;
        val = val * 10ull + static_cast<uint64_t>(c - '0');
        if (val > 0xFFFFFFFFull) return false;
    }
    out = static_cast<uint32_t>(val);
    return true;
}

const char* codec_name(a2dp_codec_id id) noexcept {
    switch (id) {
        case A2DP_SEL_LDAC: return "LDAC";
        case A2DP_SEL_SBC: return "SBC";
        default: return "None";
    }
}

const char* state_name(ConnectionState st) noexcept {
    switch (st) {
        case ConnectionState::Disconnected: return "Disconnected";
        case ConnectionState::ConnectedIdle: return "ConnectedIdle";
        case ConnectionState::Negotiating: return "Negotiating";
        case ConnectionState::Streaming: return "Streaming";
        case ConnectionState::ServiceUnavailable: return "ServiceUnavailable";
    }
    return "Unknown";
}

const char* binding_name(binding::BindingKind kind) noexcept {
    switch (kind) {
        case binding::BindingKind::MicrosoftInbox: return "WindowsDefault";
        case binding::BindingKind::CustomDriver: return "WindowsHiResBT";
        default: return "OtherOrUnknown";
    }
}

const char* pcm_format_name(PcmFormat fmt) noexcept {
    switch (fmt) {
        case PcmFormat::S16LE: return "S16LE";
        case PcmFormat::S24LE: return "S24LE";
        case PcmFormat::S32LE: return "S32LE";
        case PcmFormat::F32LE: return "F32LE";
    }
    return "Unknown";
}

void sanitize_codec_prefs(a2dp::CodecPreferences& c) noexcept {
    c.ldac_freq_mask &= (LDAC_FREQ_44100 | LDAC_FREQ_48000 | LDAC_FREQ_88200 | LDAC_FREQ_96000);
    if (c.ldac_freq_mask == 0u) {
        c.ldac_freq_mask = LDAC_FREQ_44100 | LDAC_FREQ_48000 | LDAC_FREQ_88200 | LDAC_FREQ_96000;
    }
    c.ldac_cm_mask &= (LDAC_CM_STEREO | LDAC_CM_DUAL);
    if (c.ldac_cm_mask == 0u) c.ldac_cm_mask = LDAC_CM_STEREO;
    if (c.ldac_pref_rate != 0u && !ldac::LdacStream::is_valid_sample_rate(c.ldac_pref_rate)) {
        c.ldac_pref_rate = 48000u;
    }
    if (c.sbc_pref_rate != 0u && !sbc::SbcStream::is_valid_sample_rate(c.sbc_pref_rate)) {
        c.sbc_pref_rate = 48000u;
    }
    c.sbc_cm_mask &= (SBC_CM_JOINT | SBC_CM_STEREO | SBC_CM_DUAL);
    if (c.sbc_cm_mask == 0u) c.sbc_cm_mask = SBC_CM_JOINT | SBC_CM_STEREO;
    c.sbc_block_mask &= (SBC_BLOCK_4 | SBC_BLOCK_8 | SBC_BLOCK_12 | SBC_BLOCK_16);
    if (c.sbc_block_mask == 0u) c.sbc_block_mask = SBC_BLOCK_4 | SBC_BLOCK_8 | SBC_BLOCK_12 | SBC_BLOCK_16;
    c.sbc_subbands_mask &= (SBC_SUBBANDS_4 | SBC_SUBBANDS_8);
    if (c.sbc_subbands_mask == 0u) c.sbc_subbands_mask = SBC_SUBBANDS_4 | SBC_SUBBANDS_8;
    c.sbc_alloc_mask &= (SBC_ALLOC_LOUDNESS | SBC_ALLOC_SNR);
    if (c.sbc_alloc_mask == 0u) c.sbc_alloc_mask = SBC_ALLOC_LOUDNESS | SBC_ALLOC_SNR;
    c.sbc_max_bitpool = std::clamp<uint8_t>(c.sbc_max_bitpool, sbc::kMinBitpool, sbc::kMaxBitpool);
    c.sbc_max_frames_per_packet = std::clamp<uint8_t>(c.sbc_max_frames_per_packet, 1u, 15u);
    if (c.ldac_abr_thresholds.critical < c.ldac_abr_thresholds.dangerous_trend ||
        c.ldac_abr_thresholds.dangerous_trend < c.ldac_abr_thresholds.safety_hq_sq) {
        c.ldac_abr_thresholds = {6u, 4u, 2u};
    }
}

void write_codec_fields(std::ostringstream& out, const char* prefix, const a2dp::CodecPreferences& c) {
    out << prefix << "allow_ldac=" << (c.allow_ldac ? 1 : 0) << '\n';
    out << prefix << "ldac_freq_mask=" << static_cast<unsigned>(c.ldac_freq_mask) << '\n';
    out << prefix << "ldac_cm_mask=" << static_cast<unsigned>(c.ldac_cm_mask) << '\n';
    out << prefix << "ldac_pref_rate=" << c.ldac_pref_rate << '\n';
    out << prefix << "ldac_quality=" << static_cast<unsigned>(c.ldac_quality) << '\n';
    out << prefix << "ldac_abr_max=" << static_cast<unsigned>(c.ldac_abr_max_quality) << '\n';
    out << prefix << "ldac_sample_format=" << static_cast<unsigned>(c.ldac_sample_format) << '\n';
    out << prefix << "enable_abr=" << (c.enable_abr ? 1 : 0) << '\n';
    out << prefix << "sbc_pref_rate=" << c.sbc_pref_rate << '\n';
    out << prefix << "sbc_cm_mask=" << static_cast<unsigned>(c.sbc_cm_mask) << '\n';
    out << prefix << "sbc_max_bitpool=" << static_cast<unsigned>(c.sbc_max_bitpool) << '\n';
    out << prefix << "sbc_max_frames=" << static_cast<unsigned>(c.sbc_max_frames_per_packet) << '\n';
}

bool apply_codec_field(a2dp::CodecPreferences& c, const std::string& field, uint32_t v) noexcept {
    if (field == "allow_ldac") { c.allow_ldac = (v != 0u); return true; }
    if (field == "ldac_freq_mask") { c.ldac_freq_mask = static_cast<uint8_t>(v & 0xFFu); return true; }
    if (field == "ldac_cm_mask") { c.ldac_cm_mask = static_cast<uint8_t>(v & 0xFFu); return true; }
    if (field == "ldac_pref_rate") { c.ldac_pref_rate = v; return true; }
    if (field == "ldac_quality" && v <= 2u) { c.ldac_quality = static_cast<ldac::Quality>(v); return true; }
    if (field == "ldac_abr_max" && v <= 2u) { c.ldac_abr_max_quality = static_cast<ldac::Quality>(v); return true; }
    if (field == "ldac_sample_format" && v <= 3u) { c.ldac_sample_format = static_cast<ldac::SampleFormat>(v); return true; }
    if (field == "enable_abr") { c.enable_abr = (v != 0u); return true; }
    if (field == "sbc_pref_rate") { c.sbc_pref_rate = v; return true; }
    if (field == "sbc_cm_mask") { c.sbc_cm_mask = static_cast<uint8_t>(v & 0xFFu); return true; }
    if (field == "sbc_max_bitpool") { c.sbc_max_bitpool = static_cast<uint8_t>((std::min)(v, uint32_t{53})); return true; }
    if (field == "sbc_max_frames") { c.sbc_max_frames_per_packet = static_cast<uint8_t>((std::min)(v, uint32_t{15})); return true; }
    return false;
}

bool is_hex_digit(char c) noexcept {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

} // namespace

std::string make_device_key(const std::string& instance_id, const std::string& container_id) {
    const std::string norm = binding::to_upper_ascii(instance_id) + "|" + binding::to_upper_ascii(container_id);
    // Double-salted 128-bit FNV-1a key avoids exposing raw PnP/MAC identity in preferences files.
    const uint64_t h1 = fnv1a_64("whbt-id-v1:" + norm);
    const uint64_t h2 = fnv1a_64("whbt-id-v1-hi:" + norm);
    return "dev_" + hex_u64(h1) + hex_u64(h2);
}

uint64_t hash_device_key(const std::string& device_key) noexcept {
    return fnv1a_64(device_key);
}

DevicePreferences DevicePrefsStore::get_or_default(const std::string& device_key) const {
    const auto it = entries_.find(device_key);
    if (it != entries_.end()) return it->second;
    return DevicePreferences{};
}

bool DevicePrefsStore::has(const std::string& device_key) const {
    return entries_.find(device_key) != entries_.end();
}

bool DevicePrefsStore::set(const std::string& device_key, const DevicePreferences& prefs) {
    if (!is_valid_key(device_key)) return false;
    const auto existing = entries_.find(device_key);
    if (existing == entries_.end() && entries_.size() >= kMaxDevices) {
        return false;
    }
    DevicePreferences clean = prefs;
    if (!clean.has_last_good && existing != entries_.end() && existing->second.has_last_good) {
        clean.has_last_good = true;
        clean.last_good_codec = existing->second.last_good_codec;
    }
    sanitize_codec_prefs(clean.codec);
    if (clean.has_last_good) sanitize_codec_prefs(clean.last_good_codec);
    clean.idle_suspend_ms = (std::min)(clean.idle_suspend_ms, uint32_t{600000});
    clean.fallback_abort_threshold = (std::min)(clean.fallback_abort_threshold, uint32_t{10});
    entries_[device_key] = clean;
    return true;
}

bool DevicePrefsStore::record_last_good(const std::string& device_key,
                                        const a2dp::CodecPreferences& active_codec) {
    if (!is_valid_key(device_key)) return false;
    DevicePreferences p = get_or_default(device_key);
    p.last_good_codec = active_codec;
    sanitize_codec_prefs(p.last_good_codec);
    p.has_last_good = true;
    return set(device_key, p);
}

bool DevicePrefsStore::rollback_to_last_good(const std::string& device_key,
                                             DevicePreferences& out_prefs) {
    const auto it = entries_.find(device_key);
    if (it == entries_.end() || !it->second.has_last_good) return false;
    it->second.codec = it->second.last_good_codec;
    out_prefs = it->second;
    return true;
}

bool DevicePrefsStore::erase(const std::string& device_key) {
    return entries_.erase(device_key) > 0u;
}

void DevicePrefsStore::clear() {
    entries_.clear();
}

std::string DevicePrefsStore::serialize() const {
    std::ostringstream out;
    out << "schema=" << kSchemaVersion << '\n';
    for (const auto& [key, prefs] : entries_) {
        out << "[device:" << key << "]\n";
        out << "profile=" << (prefs.profile == ListeningProfile::LowLatency ? 1 : 0) << '\n';
        out << "idle_suspend_ms=" << prefs.idle_suspend_ms << '\n';
        out << "fallback_abort_threshold=" << prefs.fallback_abort_threshold << '\n';
        write_codec_fields(out, "", prefs.codec);
        out << "has_last_good=" << (prefs.has_last_good ? 1 : 0) << '\n';
        if (prefs.has_last_good) {
            write_codec_fields(out, "lg_", prefs.last_good_codec);
        }
    }
    return out.str();
}

bool DevicePrefsStore::parse(const std::string& text, std::string& error) {
    if (text.size() > 262144u) {
        error = "Preferences file exceeds 256 KB limit";
        return false;
    }
    std::map<std::string, DevicePreferences> parsed;
    std::istringstream in(text);
    std::string line;
    bool saw_schema = false;
    std::string current_key;
    DevicePreferences current{};

    auto flush_current = [&]() {
        if (!current_key.empty()) {
            sanitize_codec_prefs(current.codec);
            if (current.has_last_good) sanitize_codec_prefs(current.last_good_codec);
            parsed[current_key] = current;
        }
    };

    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;

        if (line.rfind("[device:", 0) == 0 && line.back() == ']') {
            flush_current();
            current_key = line.substr(8u, line.size() - 9u);
            if (!is_valid_key(current_key)) {
                error = "Invalid device key in preferences";
                return false;
            }
            if (parsed.size() >= kMaxDevices) {
                error = "Too many device entries in preferences";
                return false;
            }
            current = DevicePreferences{};
            continue;
        }

        const size_t eq = line.find('=');
        if (eq == std::string::npos || eq == 0u) {
            error = "Malformed key=value line in preferences";
            return false;
        }
        const std::string k = line.substr(0, eq);
        const std::string val_str = line.substr(eq + 1u);
        uint32_t v = 0;
        if (!parse_u32(val_str, v)) {
            error = "Invalid numeric value for key: " + k;
            return false;
        }

        if (current_key.empty()) {
            if (k == "schema") {
                if (v != kSchemaVersion) {
                    error = "Unsupported preferences schema version";
                    return false;
                }
                saw_schema = true;
                continue;
            }
            error = "Unexpected top-level key: " + k;
            return false;
        }

        if (k == "profile" && v <= 1u) {
            current.profile = (v == 1u) ? ListeningProfile::LowLatency : ListeningProfile::HighQuality;
        } else if (k == "idle_suspend_ms") {
            current.idle_suspend_ms = (std::min)(v, uint32_t{600000});
        } else if (k == "fallback_abort_threshold") {
            current.fallback_abort_threshold = (std::min)(v, uint32_t{10});
        } else if (k == "has_last_good") {
            current.has_last_good = (v != 0u);
        } else if (k.rfind("lg_", 0) == 0) {
            if (!apply_codec_field(current.last_good_codec, k.substr(3u), v)) {
                error = "Unknown or invalid last_good field: " + k;
                return false;
            }
        } else if (!apply_codec_field(current.codec, k, v)) {
            error = "Unknown or invalid device field: " + k;
            return false;
        }
    }

    flush_current();
    if (!saw_schema) {
        error = "Missing preferences schema header";
        return false;
    }
    entries_ = std::move(parsed);
    return true;
}

bool DevicePrefsStore::load_file(const std::wstring& path, std::string& error) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        error = "Preferences file does not exist or cannot be opened";
        return false;
    }
    std::ostringstream buf;
    buf << in.rdbuf();
    if (!in && !in.eof()) {
        error = "Failed reading preferences file";
        return false;
    }
    return parse(buf.str(), error);
}

bool DevicePrefsStore::save_file(const std::wstring& path, std::string& error) const {
    const size_t slash = path.find_last_of(L"\\/");
    if (slash != std::wstring::npos && slash > 0u) {
        const std::wstring dir = path.substr(0, slash);
        (void)CreateDirectoryW(dir.c_str(), nullptr);
    }
    const std::wstring tmp_path = path + L".tmp";
    const std::string data = serialize();
    {
        std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            error = "Failed opening temporary preferences file";
            return false;
        }
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        out.flush();
        if (!out) {
            error = "Failed writing temporary preferences file";
            return false;
        }
    }
    if (!MoveFileExW(tmp_path.c_str(), path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        (void)DeleteFileW(tmp_path.c_str());
        error = "Atomic replace of preferences file failed";
        return false;
    }
    return true;
}

EngineConfig DevicePrefsStore::to_engine_config(const DevicePreferences& prefs, bool realtime_pacing) {
    EngineConfig cfg{};
    cfg.codec = prefs.codec;
    sanitize_codec_prefs(cfg.codec);
    cfg.codec.ldac_abr_thresholds = (prefs.profile == ListeningProfile::LowLatency)
        ? ldac::AbrThresholds{4u, 3u, 1u}
        : ldac::AbrThresholds{6u, 4u, 2u};
    cfg.codec.sbc_max_frames_per_packet = (prefs.profile == ListeningProfile::LowLatency)
        ? 4u
        : (cfg.codec.sbc_max_frames_per_packet ? cfg.codec.sbc_max_frames_per_packet : 15u);
    cfg.enable_resampling = true;
    cfg.enable_realtime_pacing = realtime_pacing;
    cfg.idle_suspend_ms = prefs.idle_suspend_ms;
    cfg.fallback_abort_threshold = prefs.fallback_abort_threshold;
    return cfg;
}

std::wstring DevicePrefsStore::default_store_path() {
    wchar_t buf[MAX_PATH]{};
    const DWORD len = GetEnvironmentVariableW(L"ProgramData", buf, MAX_PATH);
    std::wstring base = (len > 0u && len < MAX_PATH) ? std::wstring(buf, len) : L"C:\\ProgramData";
    return base + L"\\WindowsHiResBt\\prefs.cfg";
}

std::string redact_sensitive_tokens(const std::string& text) {
    std::string out = text;
    // 1. Scrub colon/dash MAC addresses (XX:XX:XX:XX:XX:XX or XX-XX-XX-XX-XX-XX).
    for (size_t i = 0; i + 17u <= out.size(); ++i) {
        const char sep = out[i + 2u];
        if (sep != ':' && sep != '-') continue;
        bool is_mac = true;
        for (size_t g = 0; g < 6u; ++g) {
            const size_t p = i + g * 3u;
            if (!is_hex_digit(out[p]) || !is_hex_digit(out[p + 1u])) { is_mac = false; break; }
            if (g < 5u && out[p + 2u] != sep) { is_mac = false; break; }
        }
        if (is_mac) {
            out.replace(i, 17u, "[REDACTED_MAC]");
        }
    }
    // 2. Scrub 12-hex Bluetooth addresses embedded in BTHENUM instance paths (e.g. &112233445566_).
    for (size_t i = 0; i < out.size(); ++i) {
        size_t run = 0;
        while (i + run < out.size() && is_hex_digit(out[i + run])) ++run;
        if (run >= 12u) {
            out.replace(i, run, "[REDACTED_HEX]");
        }
    }
    // 3. Scrub GUIDs {xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx}.
    for (size_t i = 0; i + 38u <= out.size(); ++i) {
        if (out[i] == '{' && out[i + 37u] == '}' &&
            out[i + 9u] == '-' && out[i + 14u] == '-' &&
            out[i + 19u] == '-' && out[i + 24u] == '-') {
            out.replace(i, 38u, "{REDACTED_GUID}");
        }
    }
    return out;
}

std::string format_redacted_diagnostics(
    size_t device_alias_index,
    binding::BindingKind binding_kind,
    const SessionSnapshot& snapshot,
    bool simulated_transport,
    uint64_t uptime_ms) {
    std::ostringstream out;
    out << "Windows Audio Control Diagnostics (Redacted)\n";
    out << "Device: Sink #" << device_alias_index << '\n';
    out << "Transport: " << (simulated_transport ? "OfflineSimulation" : "BthPortDriver") << '\n';
    out << "DriverBinding: " << binding_name(binding_kind) << '\n';
    out << "SessionId: " << snapshot.session_id << " (seq " << snapshot.snapshot_seq << ")\n";
    out << "ServiceUptimeMs: " << uptime_ms << '\n';
    out << "State: " << state_name(snapshot.state)
        << (snapshot.idle_suspended ? " (IdleSuspended)" : "") << '\n';
    out << "Profile: " << (snapshot.profile == ListeningProfile::LowLatency ? "LowLatency" : "HighQuality") << '\n';
    out << "Codec: requested=" << codec_name(snapshot.requested_codec)
        << ", active=" << codec_name(snapshot.active_codec)
        << (snapshot.state == ConnectionState::Streaming && snapshot.active_codec == A2DP_SEL_NONE
                ? " (no audio sent yet)" : "")
        << (snapshot.pending_renegotiation ? " (ReconnectRequired)" : "") << '\n';
    out << "Format: source=" << snapshot.source_sample_rate << " Hz " << pcm_format_name(snapshot.source_format)
        << ", encoder=" << snapshot.sample_rate << " Hz"
        << ", resampling=" << (snapshot.resampling_active ? "yes" : "no") << '\n';
    out << "Bitrate: target=" << snapshot.target_bitrate_kbps << " kbps"
        << ", abr=" << (snapshot.abr_enabled ? "on" : "off")
        << ", bitrate_changes=" << snapshot.bitrate_change_count << '\n';
    if (snapshot.active_codec == A2DP_SEL_SBC) {
        out << "SbcActive: cm=0x" << std::hex << static_cast<unsigned>(snapshot.active_sbc_channel_mode)
            << std::dec << ", bitpool=" << static_cast<unsigned>(snapshot.active_sbc_bitpool) << '\n';
    }
    out << "PeerCapabilities: discovered=" << (snapshot.peer_caps.discovered ? "yes" : "no")
        << ", ldac=" << (snapshot.peer_caps.supports_ldac ? "yes" : "no")
        << ", sbc=" << (snapshot.peer_caps.supports_sbc ? "yes" : "no")
        << ", aac=" << (snapshot.peer_caps.supports_aac ? "yes" : "no")
        << ", delay_report_ms=" << (snapshot.peer_caps.delay_100us / 10u) << '.'
        << (snapshot.peer_caps.delay_100us % 10u) << '\n';
    out << "TxCounters: submitted=" << snapshot.tx_stats.submitted
        << ", completed=" << snapshot.tx_stats.completed
        << ", failed=" << snapshot.tx_stats.failed
        << ", cancelled=" << snapshot.tx_stats.cancelled
        << ", dropped=" << snapshot.tx_stats.dropped << '\n';
    out << "PcmCounters: underruns=" << snapshot.pcm_underruns
        << ", overruns=" << snapshot.pcm_overruns
        << ", stall_clamps=" << snapshot.pacer_stall_clamps << '\n';
    if (!snapshot.fallback_reason.empty()) {
        out << "FallbackReason: " << redact_sensitive_tokens(snapshot.fallback_reason) << '\n';
    }
    return redact_sensitive_tokens(out.str());
}

} // namespace whbt

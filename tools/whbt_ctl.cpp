#include "audio_capture.h"
#include "device_binding.h"
#include "pnp_probe_win.h"
#include "service_ipc.h"

extern "C" {
#include "a2dp_codec.h"
}

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

std::wstring widen_utf8(const char* text) {
    if (!text || !text[0]) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
    if (needed <= 1) return {};
    std::wstring out(static_cast<size_t>(needed - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text, -1, out.data(), needed);
    return out;
}

const char* ipc_status_name(whbt::IpcStatus st) noexcept {
    switch (st) {
        case whbt::IpcStatus::Ok: return "Ok";
        case whbt::IpcStatus::InvalidRequest: return "InvalidRequest";
        case whbt::IpcStatus::UnsupportedVersion: return "UnsupportedVersion";
        case whbt::IpcStatus::UnknownCommand: return "UnknownCommand";
        case whbt::IpcStatus::NotFound: return "NotFound";
        case whbt::IpcStatus::NotReady: return "NotReady";
        case whbt::IpcStatus::Busy: return "Busy";
        case whbt::IpcStatus::Denied: return "Denied";
        case whbt::IpcStatus::Failed: return "Failed";
    }
    return "Unknown";
}

const char* codec_label(uint8_t c) noexcept {
    switch (c) {
        case A2DP_SEL_LDAC: return "LDAC";
        case A2DP_SEL_SBC: return "SBC";
        default: return "None";
    }
}

const char* state_label(uint8_t s) noexcept {
    switch (s) {
        case 0: return "Disconnected";
        case 1: return "ConnectedIdle";
        case 2: return "Negotiating";
        case 3: return "Streaming";
        case 4: return "ServiceUnavailable";
        default: return "Unknown";
    }
}

const char* binding_label(uint8_t b) noexcept {
    switch (b) {
        case 0: return "WindowsDefault";
        case 1: return "WindowsHiResBT";
        default: return "OtherOrUnknown";
    }
}

void print_usage() {
    std::fprintf(
        stderr,
        "Usage: whbt_ctl [--pipe \\\\.\\pipe\\Name] <command> [args...]\n"
        "Commands:\n"
        "  ping                                  Check service reachability\n"
        "  status                                Show active session snapshot\n"
        "  devices                               List A2DP sinks tracked by service\n"
        "  select <device_key>                   Select active device in service view\n"
        "  profile <hq|ll>                       Switch HighQuality or LowLatency profile\n"
        "  codec <ldac|sbc|sbc-xq> [--rate HZ] [--quality hq|sq|mq|auto] [--renegotiate]\n"
        "  quality <hq|sq|mq>                    Switch live LDAC quality (when ABR is off)\n"
        "  reconnect                             Connect the headset again, or renegotiate the active stream\n"
        "  rollback                              Restore last-known-good codec preferences\n"
        "  notify                                Poll pending codec-change notification\n"
        "  diagnostics                           Print redacted copy-safe diagnostics\n"
        "  endpoints                             List active Windows render endpoints (read-only)\n"
        "  offline-devices                       Read-only PnP A2DP list without service\n");
}

} // namespace

int main(int argc, char** argv) {
    std::wstring pipe_name = whbt::kDefaultIpcPipeName;
    int idx = 1;
    while (idx < argc && std::strcmp(argv[idx], "--pipe") == 0) {
        if (idx + 1 >= argc) {
            print_usage();
            return 1;
        }
        pipe_name = widen_utf8(argv[idx + 1]);
        idx += 2;
    }

    if (idx >= argc) {
        print_usage();
        return 1;
    }

    const char* cmd = argv[idx++];
    if (std::strcmp(cmd, "endpoints") == 0) {
        std::vector<whbt::AudioEndpointInfo> eps;
        std::string err;
        if (!whbt::enumerate_render_endpoints_readonly(eps, err)) {
            std::fprintf(stderr, "Error: %s\n", err.c_str());
            return 1;
        }
        std::printf("Active Windows Render Endpoints (read-only): %zu\n", eps.size());
        for (size_t i = 0; i < eps.size(); ++i) {
            const auto& e = eps[i];
            std::printf("  [%zu]%s %s | %u Hz %u ch %u-bit%s | bt=%u hfp=%u\n",
                        i + 1u,
                        e.is_default_console ? "*" : " ",
                        e.friendly_name.c_str(),
                        e.mix_sample_rate,
                        e.mix_channels,
                        e.mix_bits_per_sample,
                        e.mix_is_float ? " float" : " PCM",
                        e.is_bluetooth ? 1u : 0u,
                        e.is_hfp_handsfree ? 1u : 0u);
        }
        return 0;
    }

    if (std::strcmp(cmd, "offline-devices") == 0) {
        std::vector<binding::PnpDeviceRecord> devs;
        std::string err;
        if (!binding::enumerate_a2dp_sinks_readonly(devs, err)) {
            std::fprintf(stderr, "Error: %s\n", err.c_str());
            return 1;
        }
        std::printf("Offline A2DP Sinks (read-only): %zu\n", devs.size());
        for (size_t i = 0; i < devs.size(); ++i) {
            std::printf("  %s\n", binding::sanitize_device_summary(devs[i], i + 1u).c_str());
        }
        return 0;
    }

    whbt::ServiceIpcClient client(pipe_name);
    whbt::IpcStatus st = whbt::IpcStatus::Failed;

    if (std::strcmp(cmd, "ping") == 0) {
        whbt::IpcPingResp r{};
        if (!client.ping(r, st)) {
            std::fprintf(stderr, "Service unavailable (%s)\n", ipc_status_name(st));
            return 1;
        }
        std::printf("OK protocol=v%u simulated=%u active_device=%u driver=%u uptime_ms=%llu\n",
                    r.protocol_version, r.flags & 1u, (r.flags >> 1) & 1u, (r.flags >> 2) & 1u,
                    static_cast<unsigned long long>(r.uptime_ms));
        return 0;
    }

    if (std::strcmp(cmd, "devices") == 0) {
        whbt::IpcDeviceListResp r{};
        if (!client.list_devices(r, st)) {
            std::fprintf(stderr, "Error: %s\n", ipc_status_name(st));
            return 1;
        }
        std::printf("Tracked A2DP devices: %u\n", r.count);
        for (uint32_t i = 0; i < r.count && i < whbt::kIpcMaxDevices; ++i) {
            const auto& e = r.entries[i];
            std::printf("  [%u]%s %s | key=%s | binding=%s | present=%u | profile=%s | ldac=%u | abr=%u\n",
                        i + 1u,
                        e.is_active ? "*" : " ",
                        whbt::read_fixed_str(e.display_name, sizeof(e.display_name)).c_str(),
                        whbt::read_fixed_str(e.device_key, sizeof(e.device_key)).c_str(),
                        binding_label(e.binding_kind),
                        e.present,
                        e.profile ? "LowLatency" : "HighQuality",
                        e.allow_ldac,
                        e.enable_abr);
        }
        return 0;
    }

    if (std::strcmp(cmd, "status") == 0) {
        whbt::IpcStatusResp r{};
        if (!client.get_status(r, st)) {
            std::fprintf(stderr, "Error: %s\n", ipc_status_name(st));
            return 1;
        }
        std::printf("Device: %s (%s)\n",
                    whbt::read_fixed_str(r.device_name, sizeof(r.device_name)).c_str(),
                    binding_label(r.binding_kind));
        std::printf("State: %s%s | Profile: %s | Session: %llu (seq %llu)\n",
                    state_label(r.state),
                    (r.flags & 8u) ? " [IdleSuspended]" : "",
                    r.profile ? "LowLatency" : "HighQuality",
                    static_cast<unsigned long long>(r.session_id),
                    static_cast<unsigned long long>(r.snapshot_seq));
        std::printf("Codec: active=%s%s requested=%s | %u Hz (src %u Hz, resample=%u) | %u kbps target | ABR=%u\n",
                    codec_label(r.active_codec),
                    (r.state == 3u && r.active_codec == A2DP_SEL_NONE) ? " (no audio sent yet)" : "",
                    codec_label(r.requested_codec),
                    r.sample_rate,
                    r.source_sample_rate,
                    (r.flags >> 1) & 1u,
                    r.target_bitrate_kbps,
                    (r.flags >> 4) & 1u);
        std::printf("Peer: ldac=%u sbc=%u aac=%u delay=%u.%u ms | PendingReneg=%u LastGood=%u\n",
                    r.peer_supports_ldac, r.peer_supports_sbc, r.peer_supports_aac,
                    r.peer_delay_100us / 10u, r.peer_delay_100us % 10u,
                    (r.flags >> 2) & 1u, (r.flags >> 5) & 1u);
        const std::string ep = whbt::read_fixed_str(r.monitored_endpoint, sizeof(r.monitored_endpoint));
        if (!ep.empty()) {
            std::printf("AudioFeed: %s%s%s\n", ep.c_str(),
                        (r.flags & 128u) ? " [Active]" : " [Idle]",
                        (r.flags & 64u) ? " [Hands-Free HFP Active]" : "");
        }
        const std::string fb = whbt::read_fixed_str(r.fallback_reason, sizeof(r.fallback_reason));
        if (!fb.empty()) std::printf("Fallback: %s\n", fb.c_str());
        return 0;
    }

    if (std::strcmp(cmd, "select") == 0 && idx < argc) {
        if (!client.select_device(argv[idx], st)) {
            std::fprintf(stderr, "Error: %s\n", ipc_status_name(st));
            return 1;
        }
        std::printf("Selected device %s\n", argv[idx]);
        return 0;
    }

    if (std::strcmp(cmd, "profile") == 0 && idx < argc) {
        uint8_t prof = 0;
        if (std::strcmp(argv[idx], "hq") == 0) prof = 0;
        else if (std::strcmp(argv[idx], "ll") == 0) prof = 1;
        else { print_usage(); return 1; }
        if (!client.set_profile("", prof, st)) {
            std::fprintf(stderr, "Error: %s\n", ipc_status_name(st));
            return 1;
        }
        std::printf("Profile updated to %s\n", prof ? "LowLatency" : "HighQuality");
        return 0;
    }

    if (std::strcmp(cmd, "codec") == 0 && idx < argc) {
        const char* mode = argv[idx++];
        whbt::IpcSetPreferencesReq req{};
        req.allow_ldac = 1u;
        req.ldac_quality = 1u; // SQ
        req.ldac_abr_max_quality = 0u; // HQ
        req.enable_abr = 1u;
        req.ldac_sample_format = 3u; // F32LE
        req.sbc_cm_mask = SBC_CM_JOINT | SBC_CM_STEREO;
        req.sbc_max_bitpool = 53u;
        req.ldac_pref_rate = 48000u;
        req.sbc_pref_rate = 48000u;
        req.idle_suspend_ms = 5000u;

        if (std::strcmp(mode, "ldac") == 0) {
            req.allow_ldac = 1u;
        } else if (std::strcmp(mode, "sbc") == 0) {
            req.allow_ldac = 0u;
            req.enable_abr = 0u;
        } else if (std::strcmp(mode, "sbc-xq") == 0) {
            req.allow_ldac = 0u;
            req.enable_abr = 0u;
            req.sbc_cm_mask = SBC_CM_DUAL;
            req.sbc_max_bitpool = 38u;
        } else {
            print_usage();
            return 1;
        }

        while (idx < argc) {
            if (std::strcmp(argv[idx], "--rate") == 0 && idx + 1 < argc) {
                const uint32_t rate = static_cast<uint32_t>(std::strtoul(argv[++idx], nullptr, 10));
                req.ldac_pref_rate = rate;
                if (rate == 44100u || rate == 48000u) req.sbc_pref_rate = rate;
            } else if (std::strcmp(argv[idx], "--quality") == 0 && idx + 1 < argc) {
                const char* q = argv[++idx];
                if (std::strcmp(q, "auto") == 0) { req.enable_abr = 1u; req.ldac_quality = 1u; }
                else if (std::strcmp(q, "hq") == 0) { req.enable_abr = 0u; req.ldac_quality = 0u; }
                else if (std::strcmp(q, "sq") == 0) { req.enable_abr = 0u; req.ldac_quality = 1u; }
                else if (std::strcmp(q, "mq") == 0) { req.enable_abr = 0u; req.ldac_quality = 2u; }
                else { print_usage(); return 1; }
            } else if (std::strcmp(argv[idx], "--renegotiate") == 0) {
                req.renegotiate_now = 1u;
            } else {
                print_usage();
                return 1;
            }
            ++idx;
        }

        if (!client.set_preferences(req, st)) {
            std::fprintf(stderr, "Error: %s\n", ipc_status_name(st));
            return 1;
        }
        std::printf("Preferences saved%s\n", req.renegotiate_now ? " and renegotiation started" : "");
        return 0;
    }

    if (std::strcmp(cmd, "quality") == 0 && idx < argc) {
        uint8_t q = 1u;
        if (std::strcmp(argv[idx], "hq") == 0) q = 0u;
        else if (std::strcmp(argv[idx], "sq") == 0) q = 1u;
        else if (std::strcmp(argv[idx], "mq") == 0) q = 2u;
        else { print_usage(); return 1; }
        if (!client.set_ldac_quality("", q, st)) {
            std::fprintf(stderr, "Error: %s\n", ipc_status_name(st));
            return 1;
        }
        std::printf("LDAC quality updated\n");
        return 0;
    }

    if (std::strcmp(cmd, "reconnect") == 0) {
        if (!client.reconnect("", st)) {
            std::fprintf(stderr, "Error: %s\n", ipc_status_name(st));
            return 1;
        }
        std::printf("Reconnect requested\n");
        return 0;
    }

    if (std::strcmp(cmd, "rollback") == 0) {
        if (!client.rollback_last_good("", st)) {
            std::fprintf(stderr, "Error: %s\n", ipc_status_name(st));
            return 1;
        }
        std::printf("Rolled back to last-known-good preferences\n");
        return 0;
    }

    if (std::strcmp(cmd, "notify") == 0) {
        whbt::IpcNotificationResp r{};
        if (!client.poll_notification(r, st)) {
            std::fprintf(stderr, "Error: %s\n", ipc_status_name(st));
            return 1;
        }
        if (!r.has_notification) {
            std::printf("No pending notifications\n");
        } else {
            std::printf("%s switched from %s to %s (%s)\n",
                        whbt::read_fixed_str(r.device_name, sizeof(r.device_name)).c_str(),
                        codec_label(r.previous_codec),
                        codec_label(r.new_codec),
                        whbt::read_fixed_str(r.reason, sizeof(r.reason)).c_str());
        }
        return 0;
    }

    if (std::strcmp(cmd, "diagnostics") == 0) {
        std::string text;
        if (!client.get_diagnostics(text, st)) {
            std::fprintf(stderr, "Error: %s\n", ipc_status_name(st));
            return 1;
        }
        std::printf("%s", text.c_str());
        return 0;
    }

    print_usage();
    return 1;
}

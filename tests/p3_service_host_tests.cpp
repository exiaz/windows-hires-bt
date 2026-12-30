#include "device_prefs.h"
#include "service_host.h"
#include "service_ipc.h"

#include <windows.h>
#include <aclapi.h>
#include <sddl.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const char* expr, int line) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

std::wstring unique_pipe(const wchar_t* tag) {
    return L"\\\\.\\pipe\\WhbtTest_" + std::to_wstring(GetCurrentProcessId()) + L"_" + tag;
}

std::wstring unique_temp_file(const wchar_t* tag) {
    wchar_t dir[MAX_PATH]{};
    GetTempPathW(MAX_PATH, dir);
    return std::wstring(dir) + L"whbt_prefs_" + std::to_wstring(GetCurrentProcessId()) + L"_" + tag + L".cfg";
}

void test_device_prefs_store_and_redaction() {
    const std::string inst_a = "BTHENUM\\{0000110B-0000-1000-8000-00805F9B34FB}_LOCALMFG&0002\\7&123456&0&AABBCCDDEEFF_C00000000";
    const std::string cont_a = "{11111111-2222-3333-4444-555555555501}";
    const std::string key_a1 = whbt::make_device_key(inst_a, cont_a);
    const std::string key_a2 = whbt::make_device_key("bthenum\\{0000110b-0000-1000-8000-00805f9b34fb}_localmfg&0002\\7&123456&0&aabbccddeeff_c00000000", cont_a);
    const std::string key_b = whbt::make_device_key(inst_a, "{11111111-2222-3333-4444-555555555599}");

    CHECK(key_a1 == key_a2);
    CHECK(key_a1 != key_b);
    CHECK(key_a1.find("AABBCCDDEEFF") == std::string::npos);
    CHECK(key_a1.find("BTHENUM") == std::string::npos);

    whbt::DevicePrefsStore store;
    whbt::DevicePreferences p{};
    p.profile = whbt::ListeningProfile::LowLatency;
    p.codec.allow_ldac = true;
    p.codec.ldac_pref_rate = 96000u;
    p.codec.ldac_quality = ldac::Quality::Hq;
    p.codec.enable_abr = false;
    p.codec.sbc_cm_mask = SBC_CM_DUAL;
    p.codec.sbc_max_bitpool = 38u;
    p.idle_suspend_ms = 3000u;
    CHECK(store.set(key_a1, p));
    CHECK(store.record_last_good(key_a1, p.codec));

    // Modify active codec, then verify atomic file round-trip and last_good rollback.
    p.codec.allow_ldac = false;
    CHECK(store.set(key_a1, p));

    const std::wstring path = unique_temp_file(L"store");
    std::string err;
    CHECK(store.save_file(path, err));

    whbt::DevicePrefsStore reloaded;
    CHECK(reloaded.load_file(path, err));
    CHECK(reloaded.has(key_a1) && !reloaded.has(key_b));
    const auto loaded = reloaded.get_or_default(key_a1);
    CHECK(loaded.profile == whbt::ListeningProfile::LowLatency);
    CHECK(!loaded.codec.allow_ldac);
    CHECK(loaded.has_last_good && loaded.last_good_codec.allow_ldac);
    CHECK(loaded.last_good_codec.ldac_pref_rate == 96000u);
    CHECK(loaded.codec.sbc_cm_mask == SBC_CM_DUAL && loaded.codec.sbc_max_bitpool == 38u);
    CHECK(loaded.idle_suspend_ms == 3000u);

    whbt::DevicePreferences rolled{};
    CHECK(reloaded.rollback_to_last_good(key_a1, rolled));
    CHECK(rolled.codec.allow_ldac && rolled.codec.ldac_pref_rate == 96000u);
    (void)DeleteFileW(path.c_str());

    // Malformed / bad schema inputs must be rejected cleanly.
    whbt::DevicePrefsStore bad;
    CHECK(!bad.parse("schema=99\n", err));
    CHECK(!bad.parse("[device:../escape]\n", err));
    CHECK(!bad.parse("schema=1\n[device:dev_1]\nunknown_key=1\n", err));
    CHECK(!bad.parse("schema=1\n[device:dev_1]\nprofile=9\n", err));

    // Redaction must scrub MAC addresses, 12-hex BTHENUM addresses, and GUIDs.
    const std::string raw =
        "MAC AA:BB:CC:DD:EE:FF dash 11-22-33-44-55-66 hex &001122334455_ guid {11111111-2222-3333-4444-555555555501}";
    const std::string clean = whbt::redact_sensitive_tokens(raw);
    CHECK(clean.find("AA:BB:CC:DD:EE:FF") == std::string::npos);
    CHECK(clean.find("11-22-33-44-55-66") == std::string::npos);
    CHECK(clean.find("001122334455") == std::string::npos);
    CHECK(clean.find("555555555501") == std::string::npos);

    whbt::SessionSnapshot snap{};
    snap.session_id = 42u;
    snap.state = whbt::ConnectionState::Streaming;
    snap.active_codec = A2DP_SEL_LDAC;
    snap.sample_rate = 48000u;
    snap.target_bitrate_kbps = 660u;
    snap.fallback_reason = "Peer AA:BB:CC:DD:EE:FF rejected";
    const std::string diag = whbt::format_redacted_diagnostics(
        1u, binding::BindingKind::CustomDriver, snap, true, 1234u);
    CHECK(diag.find("Sink #1") != std::string::npos);
    CHECK(diag.find("AA:BB:CC:DD:EE:FF") == std::string::npos);
    CHECK(diag.find("target=660 kbps") != std::string::npos);
}

void test_ipc_security_and_protocol_validation() {
    const std::wstring pipe = unique_pipe(L"sec");
    whbt::ServiceIpcServer server;
    std::string err;
    CHECK(server.start(pipe, [](whbt::IpcCmd cmd, const std::vector<uint8_t>&, std::vector<uint8_t>&) {
        if (cmd == whbt::IpcCmd::Ping) return whbt::IpcStatus::Ok;
        return whbt::IpcStatus::UnknownCommand;
    }, err));

    // Verify kernel DACL on the live Named Pipe allows SY/BA/IU and excludes Everyone (WD) & Anonymous (AN).
    HANDLE h = CreateFileW(pipe.c_str(), READ_CONTROL, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE);
    if (h != INVALID_HANDLE_VALUE) {
        PSECURITY_DESCRIPTOR sd = nullptr;
        const DWORD rc = GetSecurityInfo(h, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION,
                                         nullptr, nullptr, nullptr, nullptr, &sd);
        CHECK(rc == ERROR_SUCCESS && sd != nullptr);
        if (rc == ERROR_SUCCESS && sd != nullptr) {
            LPWSTR sddl = nullptr;
            CHECK(ConvertSecurityDescriptorToStringSecurityDescriptorW(
                sd, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &sddl, nullptr) != FALSE);
            if (sddl) {
                const std::wstring s(sddl);
                CHECK(s.find(L";;;SY)") != std::wstring::npos);
                CHECK(s.find(L";;;BA)") != std::wstring::npos);
                CHECK(s.find(L";;;IU)") != std::wstring::npos);
                CHECK(s.find(L";;;WD)") == std::wstring::npos);
                CHECK(s.find(L";;;AN)") == std::wstring::npos);
                LocalFree(sddl);
            }
            LocalFree(sd);
        }
        CloseHandle(h);
    }

    // Raw malformed messages (bad magic / bad version / unknown cmd) must return error cleanly.
    auto send_raw_hdr = [&](whbt::IpcHeader bad_hdr, whbt::IpcStatus expected) {
        HANDLE c = INVALID_HANDLE_VALUE;
        for (int attempt = 0; attempt < 20; ++attempt) {
            c = CreateFileW(pipe.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (c != INVALID_HANDLE_VALUE) break;
            if (GetLastError() == ERROR_PIPE_BUSY) {
                WaitNamedPipeW(pipe.c_str(), 200u);
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        }
        CHECK(c != INVALID_HANDLE_VALUE);
        if (c == INVALID_HANDLE_VALUE) return;
        DWORD mode = PIPE_READMODE_MESSAGE;
        CHECK(SetNamedPipeHandleState(c, &mode, nullptr, nullptr) != FALSE);
        whbt::IpcHeader resp{};
        DWORD got = 0;
        CHECK(TransactNamedPipe(c, &bad_hdr, sizeof(bad_hdr), &resp, sizeof(resp), &got, nullptr) != FALSE);
        CHECK(got == sizeof(resp));
        CHECK(resp.magic == whbt::kIpcMagic && resp.status == static_cast<uint32_t>(expected));
        CloseHandle(c);
    };
    send_raw_hdr({0xDEADBEEFu, whbt::kIpcVersion, 1u, 0u, 0u}, whbt::IpcStatus::InvalidRequest);
    send_raw_hdr({whbt::kIpcMagic, 99u, 1u, 0u, 0u}, whbt::IpcStatus::UnsupportedVersion);
    send_raw_hdr({whbt::kIpcMagic, whbt::kIpcVersion, 999u, 0u, 0u}, whbt::IpcStatus::UnknownCommand);

    server.stop();
}

void test_service_host_sim_e2e_ipc_and_persistence() {
    const std::wstring pipe = unique_pipe(L"sim");
    const std::wstring prefs_path = unique_temp_file(L"host_e2e");
    (void)DeleteFileW(prefs_path.c_str());

    std::string target_key;
    std::string control_key;

    {
        whbt::ServiceHost host;
        whbt::ServiceHostOptions opts{};
        opts.pipe_name = pipe;
        opts.prefs_path = prefs_path;
        opts.persist_prefs = true;
        opts.simulated = true;
        opts.start_ipc = true;
        opts.start_background_loop = true;
        opts.realtime_pacing = false; // Fast deterministic streaming in test
        opts.sim_tick_ms = 5u;

        std::string err;
        CHECK(host.start(opts, err));

        whbt::ServiceIpcClient client(pipe);
        whbt::IpcStatus st = whbt::IpcStatus::Failed;

        whbt::IpcPingResp ping{};
        CHECK(client.ping(ping, st));
        CHECK(ping.protocol_version == whbt::kIpcVersion);
        CHECK((ping.flags & 1u) != 0u && (ping.flags & 2u) != 0u && (ping.flags & 4u) != 0u);

        whbt::IpcDeviceListResp devs{};
        CHECK(client.list_devices(devs, st));
        CHECK(devs.count == 2u && devs.active_index == 0u);
        target_key = whbt::read_fixed_str(devs.entries[0].device_key, sizeof(devs.entries[0].device_key));
        control_key = whbt::read_fixed_str(devs.entries[1].device_key, sizeof(devs.entries[1].device_key));
        CHECK(devs.entries[0].binding_kind == static_cast<uint8_t>(binding::BindingKind::CustomDriver));
        CHECK(devs.entries[1].binding_kind == static_cast<uint8_t>(binding::BindingKind::MicrosoftInbox));

        // Wait up to 3 s for simulated A2DP session to confirm active LDAC streaming and record last_good.
        whbt::IpcStatusResp status{};
        bool ldac_ready = false;
        for (int i = 0; i < 150; ++i) {
            if (client.get_status(status, st) &&
                status.state == static_cast<uint8_t>(whbt::ConnectionState::Streaming) &&
                status.active_codec == A2DP_SEL_LDAC &&
                (status.flags & 32u) != 0u) {
                ldac_ready = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        CHECK(ldac_ready);
        CHECK(status.sample_rate == 48000u);
        CHECK(status.peer_discovered == 1u && status.peer_supports_ldac == 1u && status.peer_supports_aac == 1u);
        CHECK(status.peer_supports_delay_reporting == 1u && status.peer_delay_100us == 1500u);

        // Zero notifications on initial LDAC connect.
        whbt::IpcNotificationResp notif{};
        CHECK(client.poll_notification(notif, st));
        CHECK(notif.has_notification == 0u);

        // Live profile switch to LowLatency persists immediately without notification.
        CHECK(client.set_profile(target_key, 1u, st));
        CHECK(client.get_status(status, st));
        CHECK(status.profile == 1u);

        // Switch active device to SBC Dual Channel (SBC-XQ 492 kbps @ 48 kHz) with renegotiate_now.
        whbt::IpcSetPreferencesReq pref_req{};
        whbt::copy_fixed_str(pref_req.device_key, sizeof(pref_req.device_key), target_key);
        pref_req.allow_ldac = 0u;
        pref_req.ldac_quality = 1u;
        pref_req.ldac_abr_max_quality = 0u;
        pref_req.enable_abr = 0u;
        pref_req.ldac_sample_format = 3u;
        pref_req.sbc_cm_mask = SBC_CM_DUAL;
        pref_req.sbc_max_bitpool = 38u;
        pref_req.renegotiate_now = 1u;
        pref_req.ldac_pref_rate = 48000u;
        pref_req.sbc_pref_rate = 48000u;
        pref_req.idle_suspend_ms = 5000u;
        pref_req.renegotiate_now = 0u;
        CHECK(client.set_preferences(pref_req, st));
        pref_req.sbc_cm_mask = SBC_CM_JOINT;
        CHECK(client.set_preferences(pref_req, st));
        CHECK(host.active_device_prefs().last_good_codec.allow_ldac);
        CHECK(client.get_status(status, st) && status.active_codec == A2DP_SEL_LDAC && (status.flags & 16u));
        pref_req.renegotiate_now = 1u;
        pref_req.sbc_cm_mask = SBC_CM_DUAL;
        CHECK(client.set_preferences(pref_req, st));

        bool sbc_ready = false;
        for (int i = 0; i < 150; ++i) {
            if (client.get_status(status, st) &&
                status.state == static_cast<uint8_t>(whbt::ConnectionState::Streaming) &&
                status.active_codec == A2DP_SEL_SBC) {
                sbc_ready = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        CHECK(sbc_ready);
        CHECK(status.active_sbc_channel_mode == SBC_CM_DUAL && status.active_sbc_bitpool == 38u);
        CHECK(status.target_bitrate_kbps == 492u);

        // Confirmed LDAC -> SBC switch yields EXACTLY 1 notification.
        CHECK(client.poll_notification(notif, st));
        CHECK(notif.has_notification == 1u);
        CHECK(notif.previous_codec == A2DP_SEL_LDAC && notif.new_codec == A2DP_SEL_SBC);
        CHECK(client.poll_notification(notif, st));
        CHECK(notif.has_notification == 0u);

        // RollbackLastGood restores the prior confirmed LDAC config and renegotiates back to LDAC.
        CHECK(client.rollback_last_good(target_key, st));
        bool rolled_back_ldac = false;
        for (int i = 0; i < 150; ++i) {
            if (client.get_status(status, st) &&
                status.state == static_cast<uint8_t>(whbt::ConnectionState::Streaming) &&
                status.active_codec == A2DP_SEL_LDAC) {
                rolled_back_ldac = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        CHECK(rolled_back_ldac);
        CHECK(client.poll_notification(notif, st));
        CHECK(notif.has_notification == 1u);
        CHECK(notif.previous_codec == A2DP_SEL_SBC && notif.new_codec == A2DP_SEL_LDAC);

        // Re-apply SBC-XQ so restart persistence test verifies custom SBC-XQ + LowLatency survival.
        CHECK(client.set_preferences(pref_req, st));
        for (int i = 0; i < 150; ++i) {
            if (client.get_status(status, st) &&
                status.state == static_cast<uint8_t>(whbt::ConnectionState::Streaming) &&
                status.active_codec == A2DP_SEL_SBC) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        CHECK(status.active_codec == A2DP_SEL_SBC);

        // Redacted diagnostics contain no raw GUID or BTHENUM instance path.
        std::string diag;
        CHECK(client.get_diagnostics(diag, st));
        CHECK(diag.find("Sink #1") != std::string::npos);
        CHECK(diag.find("SIM_WH950NB_01") == std::string::npos);
        CHECK(diag.find("555555555501") == std::string::npos);

        // Power suspend tears down stream; power resume brings it back cleanly.
        host.on_power_suspend();
        CHECK(client.get_status(status, st));
        CHECK(status.state == static_cast<uint8_t>(whbt::ConnectionState::Disconnected));
        host.on_power_resume();
        bool resumed = false;
        for (int i = 0; i < 150; ++i) {
            if (client.get_status(status, st) &&
                status.state == static_cast<uint8_t>(whbt::ConnectionState::Streaming)) {
                resumed = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        CHECK(resumed);

        // The user command connects a headset that left. It does not only renegotiate a live stream.
        CHECK(client.sim_control(whbt::IpcSimAction::DisconnectSink, st));
        CHECK(client.get_status(status, st));
        CHECK(status.state == static_cast<uint8_t>(whbt::ConnectionState::Disconnected));
        CHECK(client.reconnect("", st));
        bool reconnected = false;
        for (int i = 0; i < 150 && !reconnected; ++i) {
            reconnected = client.get_status(status, st) &&
                status.state == static_cast<uint8_t>(whbt::ConnectionState::Streaming);
            if (!reconnected) std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        CHECK(reconnected);

        // Select Microsoft control device -> shows WindowsDefault with unknown/none active codec,
        // without touching target_key's saved preferences.
        CHECK(client.select_device(control_key, st));
        CHECK(client.get_status(status, st));
        CHECK(status.binding_kind == static_cast<uint8_t>(binding::BindingKind::MicrosoftInbox));
        CHECK(status.active_codec == A2DP_SEL_NONE);

        // Switch back to target device and verify preferences retained.
        CHECK(client.select_device(target_key, st));
        host.stop();
    }

    // Restart a fresh ServiceHost using the persisted prefs file -> verify settings survived restart!
    {
        whbt::ServiceHost host2;
        whbt::ServiceHostOptions opts{};
        opts.pipe_name = pipe;
        opts.prefs_path = prefs_path;
        opts.persist_prefs = true;
        opts.simulated = true;
        opts.start_ipc = true;
        opts.start_background_loop = true;
        opts.realtime_pacing = false;
        opts.sim_tick_ms = 5u;

        std::string err;
        CHECK(host2.start(opts, err));
        const auto saved = host2.active_device_prefs();
        CHECK(saved.profile == whbt::ListeningProfile::LowLatency);
        CHECK(!saved.codec.allow_ldac);
        CHECK(saved.codec.sbc_cm_mask == SBC_CM_DUAL && saved.codec.sbc_max_bitpool == 38u);
        CHECK(saved.has_last_good);
        host2.stop();
    }
    (void)DeleteFileW(prefs_path.c_str());
}

void test_sustained_realtime_streams() {
    whbt::ServiceHost host;
    whbt::ServiceHostOptions opts{};
    opts.pipe_name = unique_pipe(L"paced");
    opts.simulated = true;
    opts.persist_prefs = false;
    std::string error;
    CHECK(host.start(opts, error));
    whbt::ServiceIpcClient client(opts.pipe_name);
    whbt::IpcStatus st{};
    whbt::IpcStatusResp snapshot{};
    for (int i = 0; i < 100 && !snapshot.tx_completed; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        if (!client.get_status(snapshot, st)) break;
    }
    CHECK(snapshot.tx_completed > 0);
    struct Mode { uint32_t kbps; uint8_t quality; };
    for (const auto mode : {Mode{990, 0}, Mode{660, 1}, Mode{330, 2}, Mode{492, 0}, Mode{357, 0}}) {
        whbt::IpcSetPreferencesReq req{};
        req.allow_ldac = mode.kbps != 492 && mode.kbps != 357;
        req.ldac_quality = mode.quality;
        req.ldac_sample_format = 3;
        req.ldac_pref_rate = req.sbc_pref_rate = 48000;
        req.sbc_cm_mask = mode.kbps == 492 ? SBC_CM_DUAL : SBC_CM_JOINT;
        req.sbc_max_bitpool = mode.kbps == 492 ? 38 : 53;
        req.renegotiate_now = 1;
        CHECK(client.set_preferences(req, st));
        for (int i = 0; i < 100; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            if (client.get_status(snapshot, st) && snapshot.target_bitrate_kbps == mode.kbps) break;
        }
        CHECK(snapshot.target_bitrate_kbps == mode.kbps);
        const auto first = snapshot.tx_completed;
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        CHECK(client.get_status(snapshot, st));
        CHECK(snapshot.state == static_cast<uint8_t>(whbt::ConnectionState::Streaming));
        CHECK(snapshot.target_bitrate_kbps == mode.kbps);
        CHECK(snapshot.tx_completed > first + (mode.kbps == 990 ? 240u : 70u));
        CHECK(!snapshot.tx_failed && !snapshot.tx_cancelled && !snapshot.tx_dropped);
    }
}

void test_live_mode_denies_sim_control() {
    const std::wstring pipe = unique_pipe(L"live");
    whbt::ServiceHost host;
    whbt::ServiceHostOptions opts{};
    opts.pipe_name = pipe;
    opts.persist_prefs = false;
    opts.simulated = false;
    opts.start_ipc = true;
    opts.start_background_loop = true;
    std::atomic<bool> switched{false};
    opts.device_enumerator = [&](std::vector<binding::PnpDeviceRecord>& out, std::string&) {
        binding::PnpDeviceRecord r{};
        r.instance_id = "BTHENUM\\{0000110B-0000-1000-8000-00805F9B34FB}_LOCALMFG&0002\\LIVE_CTRL";
        r.container_id = "{22222222-2222-2222-2222-222222222222}";
        r.friendly_name = "Control Headset";
        r.service_name = binding::kMicrosoftA2dpService;
        r.inf_name = binding::kMicrosoftA2dpInf;
        r.present = true;
        if (switched.load()) {
            r.service_name = binding::kBthDriverService;
            r.inf_name = "oem42.inf";
            r.present = false;
        }
        out.push_back(std::move(r));
        return true;
    };

    std::string err;
    CHECK(host.start(opts, err));

    whbt::ServiceIpcClient client(pipe);
    whbt::IpcStatus st = whbt::IpcStatus::Ok;
    CHECK(!client.sim_control(whbt::IpcSimAction::TriggerLdacReject, st));
    CHECK(st == whbt::IpcStatus::Denied);

    whbt::IpcPingResp ping{};
    CHECK(client.ping(ping, st));
    CHECK((ping.flags & 1u) == 0u && (ping.flags & 4u) == 0u);
    switched.store(true);
    whbt::IpcStatusResp snapshot{};
    for (int i = 0; i < 60; ++i) {
        if (client.get_status(snapshot, st) &&
            snapshot.binding_kind == static_cast<uint8_t>(binding::BindingKind::CustomDriver)) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    CHECK(snapshot.binding_kind == static_cast<uint8_t>(binding::BindingKind::CustomDriver));
    CHECK(client.ping(ping, st) && (ping.flags & 4u) == 0u);
    host.stop();
}

} // namespace

int main() {
    test_device_prefs_store_and_redaction();
    test_ipc_security_and_protocol_validation();
    test_service_host_sim_e2e_ipc_and_persistence();
    test_live_mode_denies_sim_control();
    test_sustained_realtime_streams();
    std::printf("p3_service_host_tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures != 0 ? 1 : 0;
}

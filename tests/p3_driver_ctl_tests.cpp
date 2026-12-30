#include "device_binding.h"
#include "device_prefs.h"
#include "driver_transaction.h"

#include <windows.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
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

std::wstring temp_dir_path(const wchar_t* tag) {
    wchar_t tmp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tmp);
    return std::wstring(tmp) + L"whbt_tx_test_" + std::to_wstring(GetCurrentProcessId()) + L"_" + tag;
}

void test_manifest_roundtrip() {
    const std::wstring dir = temp_dir_path(L"mf");
    const std::wstring path = dir + L"\\driver-transactions.tsv";

    whbt::DriverTransactionManifest m;
    m.record_staged_inf("oem42.inf");
    m.record_staged_inf("OEM42.INF"); // duplicate case-insensitive ignored
    CHECK(m.staged_oem_infs.size() == 1u);

    whbt::DriverTransactionEntry e{};
    e.instance_id = "BTHENUM\\{0000110B-0000-1000-8000-00805F9B34FB}_LOCALMFG&0002\\7&1111&0&AABBCCDDEEFF";
    e.container_id = "{11111111-2222-3333-4444-555555555555}";
    e.device_key = whbt::make_device_key(e.instance_id, e.container_id);
    e.prior_service = "BthA2dp";
    e.prior_inf = "microsoft_bluetooth_a2dp_src.inf";
    e.custom_service = "WhbtBth";
    e.oem_inf = "oem42.inf";
    e.timestamp_utc = "2026-12-30T21:40:00Z";
    m.upsert_switched(e);
    CHECK(m.switched_devices.size() == 1u);

    std::string err;
    CHECK(m.save_file(path, err));
    CHECK(err.empty());

    whbt::DriverTransactionManifest loaded;
    CHECK(loaded.load_file(path, err));
    CHECK(loaded.staged_oem_infs.size() == 1u);
    CHECK(loaded.staged_oem_infs[0] == "oem42.inf");
    CHECK(loaded.switched_devices.size() == 1u);
    const auto* found = loaded.find_by_device_key(e.device_key);
    CHECK(found != nullptr);
    CHECK(found && found->prior_inf == "microsoft_bluetooth_a2dp_src.inf");
    CHECK(found && found->oem_inf == "oem42.inf");
    const auto good = loaded.serialize();
    CHECK(!loaded.parse(good + "STAGE\tbad.inf\n", err));
    CHECK(!loaded.parse(good.substr(0, good.size() - 1), err));
    CHECK(!loaded.parse(good + good.substr(good.find("SWITCH")), err));
    {
        std::ofstream damaged(std::filesystem::path(path), std::ios::binary | std::ios::trunc);
        damaged << std::string(40, '\0');
    }
    CHECK(!loaded.load_file(path, err) && !err.empty());
    CHECK(std::filesystem::file_size(path) == 40u);
    CHECK(loaded.serialize() == good);

    CHECK(loaded.remove_switched_by_instance(e.instance_id));
    CHECK(loaded.switched_devices.empty());
    CHECK(loaded.remove_staged_inf("OEM42.INF"));
    CHECK(loaded.staged_oem_infs.empty());

    std::error_code ec;
    std::filesystem::remove_all(std::filesystem::path(dir), ec);
}

void test_manifest_rejects_corrupt() {
    whbt::DriverTransactionManifest m;
    std::string err;
    CHECK(!m.parse("WRONG_HEADER\n", err));
    CHECK(!m.parse("WHBT_DRIVER_TX_V1\nSTAGE\n", err));
    CHECK(!m.parse("WHBT_DRIVER_TX_V1\nSWITCH\tonly_two\n", err));
    CHECK(!m.parse("WHBT_DRIVER_TX_V1\nBOGUS\tvalue\n", err));
}

void test_device_key_resolution() {
    binding::PnpDeviceRecord d1{};
    d1.instance_id = "BTHENUM\\{0000110B-0000-1000-8000-00805F9B34FB}_LOCALMFG&0002\\7&1&0&112233445566";
    d1.container_id = "{AAAAAAAA-BBBB-CCCC-DDDD-111111111111}";
    d1.friendly_name = "WH950NB";
    d1.service_name = "BthA2dp";
    d1.inf_name = "microsoft_bluetooth_a2dp_src.inf";

    binding::PnpDeviceRecord d2{};
    d2.instance_id = "BTHENUM\\{0000110B-0000-1000-8000-00805F9B34FB}_LOCALMFG&0002\\7&2&0&665544332211";
    d2.container_id = "{AAAAAAAA-BBBB-CCCC-DDDD-222222222222}";
    d2.friendly_name = "ROSE CAMBRIAN";
    d2.service_name = "BthA2dp";
    d2.inf_name = "microsoft_bluetooth_a2dp_src.inf";

    // Non-A2DP AVRCP must never be resolved.
    binding::PnpDeviceRecord avrcp{};
    avrcp.instance_id = "BTHENUM\\{0000110E-0000-1000-8000-00805F9B34FB}_LOCALMFG&0002\\7&1&0&112233445566";
    avrcp.container_id = d1.container_id;
    avrcp.friendly_name = "WH950NB Avrcp";

    const std::vector<binding::PnpDeviceRecord> list{d1, d2, avrcp};
    const binding::TargetSelector target{d1.instance_id, d1.container_id};
    auto after = list;
    std::string err;
    auto verified = [&] { return whbt::verify_binding_change(list, after, target, "WhbtBth", "oem42.inf", err); };
    CHECK(!verified());
    after[0].service_name = "WhbtBth";
    CHECK(!verified());
    after[0].inf_name = "OEM42.INF";
    CHECK(verified());
    after[1].service_name = "WhbtBth";
    CHECK(!verified());
    after.clear();
    CHECK(!verified());
    auto driverless = list;
    for (auto& d : driverless) {
        d.service_name.clear();
        d.inf_name.clear();
        d.driverless = true;
    }
    after = driverless;
    after[0] = d1;
    CHECK(whbt::verify_binding_change(driverless, after, target, d1.service_name, d1.inf_name, err));
    after[1].driverless = false; // Failed property reads cannot prove isolation.
    CHECK(!whbt::verify_binding_change(driverless, after, target, d1.service_name, d1.inf_name, err));
    const std::string key1 = whbt::make_device_key(d1.instance_id, d1.container_id);
    const std::string avrcp_key = whbt::make_device_key(avrcp.instance_id, avrcp.container_id);

    const auto r1 = whbt::resolve_target_by_device_key(list, key1);
    CHECK(r1.status == binding::ResolveStatus::Resolved);
    CHECK(r1.device.instance_id == d1.instance_id);

    const auto r_avrcp = whbt::resolve_target_by_device_key(list, avrcp_key);
    CHECK(r_avrcp.status == binding::ResolveStatus::NotFound);

    const auto r_missing = whbt::resolve_target_by_device_key(list, "deadbeef");
    CHECK(r_missing.status == binding::ResolveStatus::NotFound);
}

void test_security_guard_blocks_unsigned_under_secure_boot() {
    const std::wstring dir = temp_dir_path(L"pkg");
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(dir), ec);

    const std::wstring inf = dir + L"\\WhbtBth.inf";
    const std::wstring sys = dir + L"\\WhbtBth.sys";
    const std::wstring cat = dir + L"\\WhbtBth.cat";

    // Missing .sys/.cat must be rejected even in lab mode.
    {
        std::ofstream(std::filesystem::path(inf)) << "[Version]\n";
        whbt::SystemSecurityStatus lab{};
        lab.secure_boot_enabled = false;
        lab.test_signing_enabled = true;
        bool trusted = false;
        std::string reason;
        CHECK(!whbt::validate_driver_package_for_system(inf, lab, trusted, reason));
    }

    // Create dummy unsigned .sys and .cat.
    std::ofstream(std::filesystem::path(sys)) << "MZ";
    std::ofstream(std::filesystem::path(cat)) << "CAT";

    // Secure Boot ON + Test Signing OFF must reject unsigned package.
    {
        whbt::SystemSecurityStatus host_sec{};
        host_sec.secure_boot_enabled = true;
        host_sec.test_signing_enabled = false;
        bool trusted = false;
        std::string reason;
        CHECK(!whbt::validate_driver_package_for_system(inf, host_sec, trusted, reason));
        CHECK(!trusted);
        CHECK(reason.find("Secure Boot") != std::string::npos);
    }

    // Secure Boot OFF + Test Signing OFF must also reject unsigned package.
    {
        whbt::SystemSecurityStatus no_ts{};
        no_ts.secure_boot_enabled = false;
        no_ts.test_signing_enabled = false;
        bool trusted = false;
        std::string reason;
        CHECK(!whbt::validate_driver_package_for_system(inf, no_ts, trusted, reason));
        CHECK(!trusted);
    }

    // Lab VM (Secure Boot OFF + Test Signing ON) permits test-signed package.
    {
        whbt::SystemSecurityStatus lab{};
        lab.secure_boot_enabled = false;
        lab.test_signing_enabled = true;
        bool trusted = false;
        std::string reason;
        CHECK(whbt::validate_driver_package_for_system(inf, lab, trusted, reason));
        CHECK(!trusted);
    }

    std::filesystem::remove_all(std::filesystem::path(dir), ec);
}

void test_live_security_query_readonly() {
    const auto sec = whbt::query_system_security_status();
    const std::string utc = whbt::current_utc_iso8601();
    CHECK(utc.size() == 20u && utc[4] == '-' && utc[10] == 'T' && utc[19] == 'Z');
    // Calling query_system_security_status() must succeed read-only without side effects.
    CHECK(sec.allows_test_signed_drivers() == (!sec.secure_boot_enabled && sec.test_signing_enabled));
}

} // namespace

int main() {
    test_manifest_roundtrip();
    test_manifest_rejects_corrupt();
    test_device_key_resolution();
    test_security_guard_blocks_unsigned_under_secure_boot();
    test_live_security_query_readonly();

    std::printf("p3_driver_ctl_tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}

#include "device_binding.h"

#include <cstdio>
#include <string>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool cond, const char* expr, int line) {
    ++g_checks;
    if (!cond) {
        ++g_failures;
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

std::vector<binding::PnpDeviceRecord> make_axioo_like_topology() {
    const std::string kLocalMfg =
        "BTHENUM\\{0000110b-0000-1000-8000-00805f9b34fb}_LOCALMFG&0046";
    const std::string kSamsungVidPid =
        "BTHENUM\\{0000110b-0000-1000-8000-00805f9b34fb}_VID&00010075_PID&a013";

    return {
        {
            "BTHENUM\\{0000110B-0000-1000-8000-00805F9B34FB}_LOCALMFG&0046\\8&1111&0&AABBCCDDEE01_C00000000",
            "{85AF6540-0000-0000-0000-000000000001}",
            "EDIFIER WH950NB",
            "BthA2dp",
            "microsoft_bluetooth_a2dp_src.inf",
            {kLocalMfg},
            true,
        },
        {
            "BTHENUM\\{0000110B-0000-1000-8000-00805F9B34FB}_LOCALMFG&0046\\8&1111&0&AABBCCDDEE02_C00000000",
            "{AEB945B0-0000-0000-0000-000000000002}",
            "ROSE CAMBRIAN",
            "BthA2dp",
            "microsoft_bluetooth_a2dp_src.inf",
            {kLocalMfg},
            false,
        },
        {
            "BTHENUM\\{0000110B-0000-1000-8000-00805F9B34FB}_VID&00010075_PID&A013\\8&1111&0&AABBCCDDEE03_C00000000",
            "{0DF22150-0000-0000-0000-000000000003}",
            "Galaxy Buds2",
            "BthA2dp",
            "microsoft_bluetooth_a2dp_src.inf",
            {kSamsungVidPid, kLocalMfg},
            false,
        },
        {
            "BTHENUM\\{0000110B-0000-1000-8000-00805F9B34FB}_VID&00010075_PID&A013\\8&1111&0&AABBCCDDEE04_C00000000",
            "{63ECFFE0-0000-0000-0000-000000000004}",
            "Galaxy Buds3 FE",
            "BthA2dp",
            "microsoft_bluetooth_a2dp_src.inf",
            {kSamsungVidPid, kLocalMfg},
            false,
        },
        // Non-110B AVRCP devnode sharing WH950NB's container: must never be bound as A2DP sink.
        {
            "BTHENUM\\{0000110E-0000-1000-8000-00805F9B34FB}_LOCALMFG&0046\\8&1111&0&AABBCCDDEE01_C00000000",
            "{85AF6540-0000-0000-0000-000000000001}",
            "EDIFIER WH950NB Avrcp Transport",
            "Microsoft_Bluetooth_AvrcpTransport",
            "microsoft_bluetooth_avrcptransport.inf",
            {"BTHENUM\\{0000110e-0000-1000-8000-00805f9b34fb}_LOCALMFG&0046"},
            true,
        },
    };
}

void test_duplicate_vid_pid_and_localmfg_collisions() {
    const auto devices = make_axioo_like_topology();
    const auto collisions = binding::find_hardware_id_collisions(devices);

    // Both LOCALMFG (4 devices) and Samsung VID/PID (2 devices) must be flagged.
    CHECK(collisions.size() == 2u);
    size_t localmfg_count = 0;
    size_t samsung_count = 0;
    for (const auto& c : collisions) {
        const std::string shape = binding::classify_hardware_id_shape(c.hardware_id);
        if (shape == "LOCALMFG") {
            localmfg_count = c.matching_instance_ids.size();
        } else if (shape == "VID:00010075/PID:A013") {
            samsung_count = c.matching_instance_ids.size();
        }
    }
    CHECK(localmfg_count == 4u);
    CHECK(samsung_count == 2u);

    // Selecting WH950NB (LOCALMFG-only) resolves uniquely, reports blast radius 4, and enforces per-instance binding.
    const auto wh_plan = binding::plan_switch_to_custom(
        devices, {devices[0].instance_id, devices[0].container_id}, "WindowsHiResBt");
    CHECK(wh_plan.status == binding::ResolveStatus::Resolved);
    CHECK(wh_plan.requires_per_instance_binding);
    CHECK(wh_plan.wildcard_blast_radius == 4u);
    CHECK(wh_plan.colliding_hardware_ids.size() == 1u);
    CHECK(wh_plan.prior_service == "BthA2dp");

    // Selecting Galaxy Buds2 (shared VID/PID) resolves only Buds2, never Buds3 FE.
    const auto buds2_plan = binding::plan_switch_to_custom(
        devices, {devices[2].instance_id, devices[2].container_id}, "WindowsHiResBt");
    CHECK(buds2_plan.status == binding::ResolveStatus::Resolved);
    CHECK(buds2_plan.target_instance_id == devices[2].instance_id);
    CHECK(buds2_plan.wildcard_blast_radius == 4u);
    CHECK(buds2_plan.colliding_hardware_ids.size() == 2u);
}

void test_ambiguous_and_invalid_selectors_cancelled() {
    auto devices = make_axioo_like_topology();

    // Empty selector rejected.
    CHECK(binding::resolve_a2dp_target(devices, {"", ""}).status == binding::ResolveStatus::InvalidSelector);

    // Unknown instance rejected.
    CHECK(binding::resolve_a2dp_target(devices, {"BTHENUM\\{0000110B-0000-1000-8000-00805F9B34FB}\\MISSING", ""}).status ==
          binding::ResolveStatus::NotFound);

    // AVRCP (0x110E) instance rejected even when explicitly passed by instance_id.
    CHECK(binding::resolve_a2dp_target(devices, {devices[4].instance_id, ""}).status ==
          binding::ResolveStatus::NonA2dpService);

    // Re-paired device whose ContainerId changed must fail ContainerMismatch.
    CHECK(binding::resolve_a2dp_target(
              devices, {devices[0].instance_id, "{FFFFFFFF-0000-0000-0000-000000000000}"}).status ==
          binding::ResolveStatus::ContainerMismatch);

    // ContainerId-only selection works when container has exactly one 0x110B (even with AVRCP in same container).
    const auto by_container = binding::resolve_a2dp_target(devices, {"", devices[0].container_id});
    CHECK(by_container.status == binding::ResolveStatus::Resolved);
    CHECK(by_container.device.instance_id == devices[0].instance_id);

    // Two 0x110B instances inside the same container must abort as Ambiguous.
    auto dup = devices[0];
    dup.instance_id = "BTHENUM\\{0000110B-0000-1000-8000-00805F9B34FB}_LOCALMFG&0046\\8&1111&0&AABBCCDDEE99_C00000001";
    devices.push_back(dup);
    CHECK(binding::resolve_a2dp_target(devices, {"", devices[0].container_id}).status ==
          binding::ResolveStatus::Ambiguous);
    CHECK(binding::plan_switch_to_custom(devices, {"", devices[0].container_id}, "WindowsHiResBt").status ==
          binding::ResolveStatus::Ambiguous);
}

void test_isolation_and_independent_restore() {
    const auto baseline = make_axioo_like_topology();
    auto after_single = baseline;
    after_single[0].service_name = "WindowsHiResBt";
    after_single[0].inf_name = "oem99.inf";

    // Good isolation: only WH950NB changed.
    const auto iso_ok = binding::verify_post_operation_isolation(
        baseline, after_single, baseline[0].instance_id);
    CHECK(iso_ok.isolated);
    CHECK(iso_ok.unexpected_changes.empty());

    // Bad isolation: wildcard INF also hijacked ROSE CAMBRIAN.
    auto after_hijack = after_single;
    after_hijack[1].service_name = "WindowsHiResBt";
    after_hijack[1].inf_name = "oem99.inf";
    const auto iso_bad = binding::verify_post_operation_isolation(
        baseline, after_hijack, baseline[0].instance_id);
    CHECK(!iso_bad.isolated);
    CHECK(iso_bad.unexpected_changes.size() == 1u);

    // Restore while 2 devices are bound must keep the driver package for the other device.
    const auto restore_shared = binding::plan_restore_to_baseline(
        after_hijack, baseline, {baseline[0].instance_id, baseline[0].container_id}, "WindowsHiResBt");
    CHECK(restore_shared.status == binding::ResolveStatus::Resolved);
    CHECK(restore_shared.restore_service == "BthA2dp");
    CHECK(restore_shared.restore_inf == "microsoft_bluetooth_a2dp_src.inf");
    CHECK(!restore_shared.can_remove_custom_package);
    CHECK(restore_shared.remaining_custom_instances == 1u);

    // Restore of the only bound device allows removing the custom driver package.
    const auto restore_last = binding::plan_restore_to_baseline(
        after_single, baseline, {baseline[0].instance_id, baseline[0].container_id}, "WindowsHiResBt");
    CHECK(restore_last.status == binding::ResolveStatus::Resolved);
    CHECK(restore_last.can_remove_custom_package);
    CHECK(restore_last.remaining_custom_instances == 0u);

    // Already on Microsoft inbox driver returns AlreadyInTargetState.
    const auto restore_noop = binding::plan_restore_to_baseline(
        baseline, baseline, {baseline[0].instance_id, baseline[0].container_id}, "WindowsHiResBt");
    CHECK(restore_noop.status == binding::ResolveStatus::AlreadyInTargetState);
}

void test_baseline_roundtrip_and_sanitization() {
    const auto devices = make_axioo_like_topology();
    const std::string serialized = binding::serialize_baseline(devices);

    std::vector<binding::PnpDeviceRecord> parsed;
    std::string err;
    CHECK(binding::parse_baseline(serialized, parsed, err));
    CHECK(err.empty());
    CHECK(parsed.size() == devices.size());
    for (size_t i = 0; i < devices.size(); ++i) {
        CHECK(parsed[i].instance_id == devices[i].instance_id);
        CHECK(parsed[i].container_id == devices[i].container_id);
        CHECK(parsed[i].friendly_name == devices[i].friendly_name);
        CHECK(parsed[i].service_name == devices[i].service_name);
        CHECK(parsed[i].inf_name == devices[i].inf_name);
        CHECK(parsed[i].present == devices[i].present);
        CHECK(parsed[i].hardware_ids == devices[i].hardware_ids);
    }

    // Sanitized output must never leak raw Bluetooth address or full Container GUID.
    const std::string summary = binding::sanitize_device_summary(devices[0], 1);
    CHECK(summary.find("AABBCCDDEE01") == std::string::npos);
    CHECK(summary.find("85AF6540-0000") == std::string::npos);
    CHECK(summary.find("EDIFIER WH950NB") != std::string::npos);
    CHECK(summary.find("LOCALMFG") != std::string::npos);

    // Corrupt baseline rejected.
    std::vector<binding::PnpDeviceRecord> bad;
    CHECK(!binding::parse_baseline("BAD_HEADER\n", bad, err));
    CHECK(!err.empty());
}

void test_full_baseline_and_restore_guards() {
    const auto baseline = make_axioo_like_topology();
    const binding::TargetSelector target{baseline[0].instance_id, baseline[0].container_id};
    const auto matches = [&](const auto& current) {
        return binding::verify_post_operation_isolation(baseline, current, std::nullopt).isolated;
    };
    const auto restore = [&](const auto& saved) {
        return binding::plan_restore_to_baseline(baseline, saved, target, "WindowsHiResBt");
    };
    CHECK(matches(baseline));
    CHECK(!binding::verify_post_operation_isolation({}, {}, std::nullopt).isolated);
    CHECK(!binding::verify_post_operation_isolation(baseline, baseline, "").isolated);
    CHECK(!binding::verify_post_operation_isolation(baseline, baseline, "missing").isolated);
    auto changed = baseline;
    changed[0].service_name = "btha2dp";
    changed[0].friendly_name = "Renamed";
    changed[0].present = false;
    CHECK(matches(changed));
    changed[0].inf_name = "oem99.inf";
    CHECK(!matches(changed));
    CHECK(restore(changed).status == binding::ResolveStatus::Resolved);
    changed[0].service_name = "WindowsHiResBt";
    CHECK(restore(changed).status == binding::ResolveStatus::InvalidSelector);
    changed[0].service_name = "BthA2dp";
    changed[0].inf_name.clear();
    CHECK(!matches(changed));
    CHECK(restore(changed).status == binding::ResolveStatus::InvalidSelector);
    changed = baseline;
    changed[0].container_id = baseline[1].container_id;
    CHECK(!matches(changed));
    CHECK(!binding::verify_post_operation_isolation(baseline, changed, target.instance_id).isolated);
    CHECK(restore(changed).status == binding::ResolveStatus::ContainerMismatch);
    changed.erase(changed.begin());
    CHECK(!matches(changed));
    CHECK(!binding::verify_post_operation_isolation(baseline, changed, target.instance_id).isolated);
    CHECK(!binding::verify_post_operation_isolation(changed, baseline, std::nullopt).isolated);
    CHECK(restore(changed).status == binding::ResolveStatus::NotFound);
    changed = baseline;
    changed.push_back(baseline[0]);
    CHECK(!matches(changed));
    CHECK(!binding::verify_post_operation_isolation(changed, baseline, std::nullopt).isolated);
    CHECK(restore(changed).status == binding::ResolveStatus::Ambiguous);
}

void test_switch_evidence_and_restore_identity() {
    using binding::ResolveStatus;
    auto before = make_axioo_like_topology();
    before[1].present = true;
    auto after = before;
    auto verify = [&](size_t index = 1, const char* inf = "oem42.inf") {
        return binding::verify_switch_and_plan_restore(before, after, index, inf);
    };
    CHECK(verify().status != ResolveStatus::Resolved); // No actual switch.
    after[0].service_name = binding::kProjectService;
    CHECK(verify().status != ResolveStatus::Resolved);
    after[0].inf_name = "OEM42.INF";
    std::swap(after[0], after[1]); // Device order may change after rebinding.
    const auto plan = verify();
    CHECK(plan.status == ResolveStatus::Resolved);
    CHECK(plan.target_instance_id == before[0].instance_id);
    CHECK(plan.restore_inf == binding::kMicrosoftA2dpInf);
    CHECK(plan.restore_service == binding::kMicrosoftA2dpService);
    CHECK(verify(2).status != ResolveStatus::Resolved);
    CHECK(verify(0).status != ResolveStatus::Resolved);
    CHECK(verify(99).status != ResolveStatus::Resolved);
    CHECK(verify(1, "oem43.inf").status != ResolveStatus::Resolved);
    for (const auto* invalid : {"oem.inf", "oemX.inf", "oem1.sys", "..\\oem1.inf"}) {
        after[1].inf_name = invalid;
        CHECK(verify(1, invalid).status != ResolveStatus::Resolved);
    }
    after[1].inf_name = "oem42.inf";
    after[1].present = false;
    CHECK(verify().status != ResolveStatus::Resolved);
    after[1].present = true;
    after[0].present = false;
    CHECK(verify().status != ResolveStatus::Resolved);
    after[0].present = true;
    after[0].inf_name = "oem42.inf";
    CHECK(verify().status != ResolveStatus::Resolved);
    after[0] = before[1];
    after[0].container_id = before[1].container_id = before[0].container_id;
    CHECK(verify().status != ResolveStatus::Resolved);

    auto avrcp = before[4];
    avrcp.hardware_ids = before[0].hardware_ids;
    CHECK(!binding::is_a2dp_sink_instance(avrcp));
    const binding::TargetSelector selector{before[0].instance_id, before[0].container_id};
    before[0].inf_name = "unexpected.inf";
    CHECK(binding::plan_switch_to_custom(before, selector, binding::kProjectService).status != ResolveStatus::Resolved);
    before[0].inf_name = binding::kMicrosoftA2dpInf;
    before[0].service_name = "Unexpected";
    CHECK(binding::plan_switch_to_custom(before, selector, binding::kProjectService).status != ResolveStatus::Resolved);
}

} // namespace

void test_sink_address() {
    const std::string prefix = "BTHENUM\\{0000110B-0000-1000-8000-00805F9B34FB}_VID&00010075_PID&A013\\8&1111&0&";
    CHECK(binding::sink_address(prefix + "AABBCCDDEE03_C00000000") == 0xAABBCCDDEE03ull);
    CHECK(binding::sink_address(prefix + "aabbccddee03_C00000000") == 0xAABBCCDDEE03ull);
    CHECK(binding::sink_address(prefix + "AABBCCDDEE03") == 0u);
    CHECK(binding::sink_address(prefix + "AABBCCDDEEXX_C00000000") == 0u);
    CHECK(binding::sink_address("USB\\VID_0000&PID_0000\\0001") == 0u);
    CHECK(binding::sink_address("") == 0u);
}

int main() {
    test_duplicate_vid_pid_and_localmfg_collisions();
    test_ambiguous_and_invalid_selectors_cancelled();
    test_isolation_and_independent_restore();
    test_baseline_roundtrip_and_sanitization();
    test_full_baseline_and_restore_guards();
    test_switch_evidence_and_restore_identity();
    test_sink_address();
    std::printf("p2_binding_tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures != 0 ? 1 : 0;
}

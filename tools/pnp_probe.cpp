#include "device_binding.h"
#include "pnp_probe_win.h"

#include <cstdio>
#include <charconv>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

void print_usage() {
    std::fprintf(
        stderr,
        "Usage: pnp_probe [--summary] [--check-collisions] [--dry-run-plan N]\n"
        "                 [--save-baseline PATH | --verify-baseline PATH | --verify-switch PATH N oemN.inf]\n"
        "For --verify-switch, N is the index in the saved baseline. Only a restore plan is printed.\n"
        "Read-only Bluetooth A2DP (0x110B) PnP inspector. Performs no driver or registry writes.\n");
}

bool parse_index(const char* text, size_t& index) {
    const auto end = text + std::strlen(text);
    const auto parsed = std::from_chars(text, end, index);
    return parsed.ec == std::errc{} && parsed.ptr == end && index != 0;
}

} // namespace

int main(int argc, char** argv) {
    bool show_summary = false;
    bool show_collisions = false;
    size_t dry_run_index = 0;
    std::string save_baseline_path;
    std::string verify_baseline_path;
    size_t switch_index = 0;
    std::string expected_inf;

    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        if (std::strcmp(arg, "--summary") == 0) {
            show_summary = true;
        } else if (std::strcmp(arg, "--check-collisions") == 0) {
            show_collisions = true;
        } else if (std::strcmp(arg, "--dry-run-plan") == 0) {
            if (i + 1 >= argc || dry_run_index || !parse_index(argv[++i], dry_run_index)) {
                std::fprintf(stderr, "Error: --dry-run-plan requires a 1-based device index\n");
                return 1;
            }
        } else if (std::strcmp(arg, "--save-baseline") == 0 || std::strcmp(arg, "--verify-baseline") == 0 ||
                   std::strcmp(arg, "--verify-switch") == 0) {
            if (i + 1 >= argc || !argv[i + 1][0] || std::strncmp(argv[i + 1], "--", 2) == 0 ||
                !save_baseline_path.empty() || !verify_baseline_path.empty()) {
                print_usage();
                return 1;
            }
            if (std::strcmp(arg, "--save-baseline") == 0) {
                save_baseline_path = argv[++i];
            } else {
                verify_baseline_path = argv[++i];
                if (std::strcmp(arg, "--verify-switch") == 0) {
                    if (i + 2 >= argc || !parse_index(argv[++i], switch_index)) {
                        print_usage();
                        return 1;
                    }
                    expected_inf = argv[++i];
                }
            }
        } else {
            print_usage();
            return 1;
        }
    }

    if (!show_summary && !show_collisions && dry_run_index == 0u &&
        save_baseline_path.empty() && verify_baseline_path.empty()) {
        show_summary = true;
        show_collisions = true;
    }

    std::vector<binding::PnpDeviceRecord> devices;
    std::string error;
    if (!binding::enumerate_a2dp_sinks_readonly(devices, error)) {
        std::fprintf(stderr, "Error: %s\n", error.c_str());
        return 1;
    }

    if (show_summary) {
        std::printf("A2DP Audio Sink (0x110B) PnP instances: %zu\n", devices.size());
        for (size_t i = 0; i < devices.size(); ++i) {
            std::printf("  %s\n", binding::sanitize_device_summary(devices[i], i + 1u).c_str());
        }
    }

    if (show_collisions) {
        const auto collisions = binding::find_hardware_id_collisions(devices);
        std::printf("Colliding Hardware IDs across 0x110B instances: %zu\n", collisions.size());
        for (const auto& c : collisions) {
            std::printf(
                "  Shape=%s | SharedBy=%zu instances\n",
                binding::classify_hardware_id_shape(c.hardware_id).c_str(),
                c.matching_instance_ids.size());
        }
    }

    if (dry_run_index > 0u) {
        if (dry_run_index > devices.size()) {
            std::fprintf(stderr, "Error: index %zu out of range (1..%zu)\n", dry_run_index, devices.size());
            return 1;
        }
        const auto& target = devices[dry_run_index - 1u];
        const binding::TargetSelector sel{target.instance_id, target.container_id};
        const auto plan = binding::plan_switch_to_custom(devices, sel, binding::kProjectService);
        std::printf(
            "Dry-run switch plan for #%zu (%s): status=%u | prior=%s/%s | per_instance=%s | wildcard_blast_radius=%zu | colliding_hwids=%zu | %s\n",
            dry_run_index,
            target.friendly_name.c_str(),
            static_cast<unsigned int>(plan.status),
            plan.prior_service.c_str(),
            plan.prior_inf.c_str(),
            plan.requires_per_instance_binding ? "REQUIRED" : "no",
            plan.wildcard_blast_radius,
            plan.colliding_hardware_ids.size(),
            plan.message.c_str());
        if (plan.status != binding::ResolveStatus::Resolved) return 1;
    }

    if (!verify_baseline_path.empty()) {
        std::ifstream in(verify_baseline_path, std::ios::binary);
        std::ostringstream data;
        if (!in || !(data << in.rdbuf())) {
            std::fprintf(stderr, "Error: cannot read baseline\n");
            return 1;
        }
        std::vector<binding::PnpDeviceRecord> baseline;
        if (!binding::parse_baseline(data.str(), baseline, error)) {
            std::fprintf(stderr, "Error: %s\n", error.c_str());
            return 1;
        }
        for (const auto& device : baseline) {
            if (!binding::is_a2dp_sink_instance(device)) {
                std::fprintf(stderr, "Error: unexpected non-A2DP baseline record\n");
                return 1;
            }
        }
        if (switch_index) {
            const auto plan = binding::verify_switch_and_plan_restore(baseline, devices, switch_index, expected_inf);
            if (plan.status != binding::ResolveStatus::Resolved) {
                std::fprintf(stderr, "Switch verification failed: %s\n", plan.message.c_str());
                return 1;
            }
            std::printf("Verified switch for baseline #%zu. Dry-run restore: %s/%s. Other custom sinks: %zu\n",
                switch_index, plan.restore_service.c_str(), plan.restore_inf.c_str(), plan.remaining_custom_instances);
            return 0;
        }
        const auto result = binding::verify_post_operation_isolation(baseline, devices, std::nullopt);
        std::printf("%s (baseline=%zu, current=%zu, changes=%zu)\n",
            result.message.c_str(), baseline.size(), devices.size(), result.unexpected_changes.size());
        return result.isolated ? 0 : 1;
    }

    if (!save_baseline_path.empty()) {
        std::ofstream out(save_baseline_path, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            std::fprintf(stderr, "Error: cannot open '%s' for baseline write\n", save_baseline_path.c_str());
            return 1;
        }
        const std::string data = binding::serialize_baseline(devices);
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        if (!out) {
            std::fprintf(stderr, "Error: failed writing baseline to '%s'\n", save_baseline_path.c_str());
            return 1;
        }
        std::printf("Saved %zu baseline records to %s\n", devices.size(), save_baseline_path.c_str());
    }

    return 0;
}

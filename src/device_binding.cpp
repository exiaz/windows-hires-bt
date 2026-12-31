#include "device_binding.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <sstream>

namespace binding {
namespace {

constexpr const char* kBaselineHeader = "WHBT_PNP_BASELINE_V1";

std::string trim_ascii(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return s.substr(start, end - start);
}

bool equals_icase(const std::string& a, const std::string& b) {
    return to_upper_ascii(a) == to_upper_ascii(b);
}

std::string sanitize_field(const std::string& value) {
    std::string out;
    out.reserve(value.size());
    for (char c : value) {
        if (c == '\t' || c == '\r' || c == '\n') {
            out.push_back(' ');
        } else {
            out.push_back(c);
        }
    }
    return out;
}

std::string redact_container_prefix(const std::string& container_id) {
    std::string clean;
    for (char c : container_id) {
        if (std::isxdigit(static_cast<unsigned char>(c))) {
            clean.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
        }
    }
    if (clean.empty()) {
        return "none";
    }
    return clean.substr(0, (std::min)(static_cast<size_t>(6), clean.size())) + "...";
}

std::vector<std::string> split_char(const std::string& input, char delim) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= input.size()) {
        const size_t pos = input.find(delim, start);
        if (pos == std::string::npos) {
            parts.push_back(input.substr(start));
            break;
        }
        parts.push_back(input.substr(start, pos - start));
        start = pos + 1;
    }
    return parts;
}

} // namespace

std::string to_upper_ascii(const std::string& text) {
    std::string out = text;
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    return out;
}

bool is_a2dp_sink_instance(const PnpDeviceRecord& record) {
    // A hardware ID must never turn a different service's devnode into the target.
    static const std::string prefix = std::string("BTHENUM\\") + kA2dpSinkServiceUuid;
    const auto id = to_upper_ascii(record.instance_id);
    if (id.rfind(prefix, 0) != 0 || id.size() <= prefix.size()) return false;
    const auto separator = id.find('\\', prefix.size());
    return (id[prefix.size()] == '_' || id[prefix.size()] == '\\') &&
        separator != std::string::npos && separator + 1 < id.size() &&
        id.find('\\', separator + 1) == std::string::npos;
}

BindingKind classify_binding(const PnpDeviceRecord& record, const std::string& custom_service) {
    if (!custom_service.empty() && equals_icase(record.service_name, custom_service)) {
        return BindingKind::CustomDriver;
    }
    if (equals_icase(record.service_name, kMicrosoftA2dpService) &&
        equals_icase(record.inf_name, kMicrosoftA2dpInf)) {
        return BindingKind::MicrosoftInbox;
    }
    return BindingKind::OtherOrUnknown;
}

ResolutionResult resolve_a2dp_target(
    const std::vector<PnpDeviceRecord>& devices,
    const TargetSelector& selector) {
    ResolutionResult res;
    const std::string want_inst = to_upper_ascii(trim_ascii(selector.instance_id));
    const std::string want_cont = to_upper_ascii(trim_ascii(selector.container_id));

    if (want_inst.empty() && want_cont.empty()) {
        res.status = ResolveStatus::InvalidSelector;
        res.message = "Target selector must specify instance_id or container_id";
        return res;
    }

    if (!want_inst.empty()) {
        std::vector<const PnpDeviceRecord*> matches;
        for (const auto& d : devices) {
            if (to_upper_ascii(trim_ascii(d.instance_id)) == want_inst) {
                matches.push_back(&d);
            }
        }
        if (matches.empty()) {
            res.status = ResolveStatus::NotFound;
            res.message = "No PnP device matches the requested instance_id";
            return res;
        }
        if (matches.size() > 1u) {
            res.status = ResolveStatus::Ambiguous;
            res.message = "Multiple records share the same instance_id";
            return res;
        }
        const PnpDeviceRecord& found = *matches.front();
        if (!is_a2dp_sink_instance(found)) {
            res.status = ResolveStatus::NonA2dpService;
            res.message = "Target PnP instance is not an A2DP Audio Sink (0x110B)";
            return res;
        }
        if (!want_cont.empty() && to_upper_ascii(trim_ascii(found.container_id)) != want_cont) {
            res.status = ResolveStatus::ContainerMismatch;
            res.message = "Device ContainerId changed (possible re-pairing); re-selection required";
            return res;
        }
        res.status = ResolveStatus::Resolved;
        res.device = found;
        res.message = "Resolved unique A2DP Audio Sink instance";
        return res;
    }

    // ContainerId-only selection: allowed only if exactly one 0x110B sink exists in that container.
    std::vector<const PnpDeviceRecord*> matches;
    for (const auto& d : devices) {
        if (is_a2dp_sink_instance(d) &&
            to_upper_ascii(trim_ascii(d.container_id)) == want_cont) {
            matches.push_back(&d);
        }
    }
    if (matches.empty()) {
        res.status = ResolveStatus::NotFound;
        res.message = "No A2DP Audio Sink (0x110B) found for requested container_id";
        return res;
    }
    if (matches.size() > 1u) {
        res.status = ResolveStatus::Ambiguous;
        res.message = "Multiple A2DP Audio Sink instances exist in the same container";
        return res;
    }
    res.status = ResolveStatus::Resolved;
    res.device = *matches.front();
    res.message = "Resolved unique A2DP Audio Sink via container_id";
    return res;
}

std::vector<HardwareIdCollision> find_hardware_id_collisions(
    const std::vector<PnpDeviceRecord>& devices) {
    std::map<std::string, std::set<std::string>> hwid_to_instances;
    for (const auto& d : devices) {
        if (!is_a2dp_sink_instance(d)) {
            continue;
        }
        const std::string inst = to_upper_ascii(trim_ascii(d.instance_id));
        if (inst.empty()) {
            continue;
        }
        for (const auto& hw : d.hardware_ids) {
            const std::string key = to_upper_ascii(trim_ascii(hw));
            if (!key.empty()) {
                hwid_to_instances[key].insert(inst);
            }
        }
    }

    std::vector<HardwareIdCollision> collisions;
    for (const auto& kv : hwid_to_instances) {
        if (kv.second.size() > 1u) {
            HardwareIdCollision c;
            c.hardware_id = kv.first;
            c.matching_instance_ids.assign(kv.second.begin(), kv.second.end());
            collisions.push_back(std::move(c));
        }
    }
    return collisions;
}

SwitchPlan plan_switch_to_custom(
    const std::vector<PnpDeviceRecord>& devices,
    const TargetSelector& selector,
    const std::string& custom_service) {
    SwitchPlan plan;
    plan.custom_service = custom_service;
    if (trim_ascii(custom_service).empty()) {
        plan.status = ResolveStatus::InvalidSelector;
        plan.message = "custom_service must not be empty";
        return plan;
    }

    const ResolutionResult resolved = resolve_a2dp_target(devices, selector);
    if (resolved.status != ResolveStatus::Resolved) {
        plan.status = resolved.status;
        plan.message = resolved.message;
        return plan;
    }

    const auto prior = classify_binding(resolved.device, custom_service);
    if (prior == BindingKind::CustomDriver) {
        plan.status = ResolveStatus::AlreadyInTargetState;
        plan.target_instance_id = resolved.device.instance_id;
        plan.target_container_id = resolved.device.container_id;
        plan.message = "Target instance is already bound to custom driver";
        return plan;
    }
    if (prior != BindingKind::MicrosoftInbox || trim_ascii(resolved.device.container_id).empty()) {
        plan.message = "Switch requires a known container and the Microsoft A2DP service and INF";
        return plan;
    }

    std::set<std::string> target_hwids;
    for (const auto& hw : resolved.device.hardware_ids) {
        const std::string key = to_upper_ascii(trim_ascii(hw));
        if (!key.empty()) {
            target_hwids.insert(key);
        }
    }

    std::set<std::string> blast_instances;
    std::set<std::string> colliding_hwids;
    const std::string target_inst_upper = to_upper_ascii(trim_ascii(resolved.device.instance_id));
    blast_instances.insert(target_inst_upper);

    for (const auto& d : devices) {
        if (!is_a2dp_sink_instance(d)) {
            continue;
        }
        const std::string inst = to_upper_ascii(trim_ascii(d.instance_id));
        for (const auto& hw : d.hardware_ids) {
            const std::string key = to_upper_ascii(trim_ascii(hw));
            if (target_hwids.count(key) != 0u) {
                blast_instances.insert(inst);
                if (inst != target_inst_upper) {
                    colliding_hwids.insert(key);
                }
            }
        }
    }

    plan.status = ResolveStatus::Resolved;
    plan.target_instance_id = resolved.device.instance_id;
    plan.target_container_id = resolved.device.container_id;
    plan.prior_service = resolved.device.service_name;
    plan.prior_inf = resolved.device.inf_name;
    plan.wildcard_blast_radius = blast_instances.size();
    plan.colliding_hardware_ids.assign(colliding_hwids.begin(), colliding_hwids.end());
    plan.requires_per_instance_binding = true;
    plan.message = colliding_hwids.empty()
        ? "Switch planned for unique instance (per-instance binding still enforced)"
        : "Switch planned with mandatory per-instance binding (HardwareId collision detected)";
    return plan;
}

RestorePlan plan_restore_to_baseline(
    const std::vector<PnpDeviceRecord>& current_devices,
    const std::vector<PnpDeviceRecord>& baseline_devices,
    const TargetSelector& selector,
    const std::string& custom_service) {
    RestorePlan plan;
    if (trim_ascii(custom_service).empty()) {
        plan.status = ResolveStatus::InvalidSelector;
        plan.message = "custom_service must not be empty";
        return plan;
    }

    const ResolutionResult current = resolve_a2dp_target(current_devices, selector);
    if (current.status != ResolveStatus::Resolved) {
        plan.status = current.status;
        plan.message = current.message;
        return plan;
    }

    const TargetSelector exact_selector{current.device.instance_id, current.device.container_id};
    const ResolutionResult baseline = resolve_a2dp_target(baseline_devices, exact_selector);
    if (baseline.status != ResolveStatus::Resolved) {
        plan.status = baseline.status;
        plan.message = "Cannot restore from baseline: " + baseline.message;
        return plan;
    }
    if (trim_ascii(current.device.container_id).empty() ||
        trim_ascii(baseline.device.service_name).empty() || trim_ascii(baseline.device.inf_name).empty()) {
        plan.message = "Restore requires a container ID and a complete baseline binding";
        return plan;
    }
    if (classify_binding(baseline.device, custom_service) == BindingKind::CustomDriver) {
        plan.message = "Restore requires a baseline captured before the custom driver was installed";
        return plan;
    }
    plan.restore_service = baseline.device.service_name;
    plan.restore_inf = baseline.device.inf_name;

    plan.target_instance_id = current.device.instance_id;
    plan.target_container_id = current.device.container_id;

    if (equals_icase(current.device.service_name, plan.restore_service) &&
        equals_icase(current.device.inf_name, plan.restore_inf)) {
        plan.status = ResolveStatus::AlreadyInTargetState;
        plan.message = "Target instance is already on its baseline driver";
        return plan;
    }

    size_t other_custom = 0;
    const std::string target_inst_upper = to_upper_ascii(trim_ascii(current.device.instance_id));
    for (const auto& d : current_devices) {
        if (!is_a2dp_sink_instance(d)) {
            continue;
        }
        if (to_upper_ascii(trim_ascii(d.instance_id)) == target_inst_upper) {
            continue;
        }
        if (classify_binding(d, custom_service) == BindingKind::CustomDriver) {
            ++other_custom;
        }
    }

    plan.status = ResolveStatus::Resolved;
    plan.remaining_custom_instances = other_custom;
    plan.can_remove_custom_package = (other_custom == 0u);
    plan.message = plan.can_remove_custom_package
        ? "Restore planned; custom driver package may be removed after instance rollback"
        : "Restore planned for target instance only; keep driver package for other bound instances";
    return plan;
}

IsolationCheckResult verify_post_operation_isolation(
    const std::vector<PnpDeviceRecord>& before_devices,
    const std::vector<PnpDeviceRecord>& after_devices,
    const std::optional<std::string>& allowed_instance_id) {
    IsolationCheckResult res;
    const std::string allowed_upper = to_upper_ascii(trim_ascii(allowed_instance_id.value_or("")));
    if (allowed_instance_id && allowed_upper.empty()) {
        res.message = "allowed_instance_id must not be empty";
        return res;
    }

    using DeviceMap = std::map<std::string, const PnpDeviceRecord*>;
    auto index_sinks = [&](const std::vector<PnpDeviceRecord>& devices, DeviceMap& index) {
        for (const auto& d : devices) {
            if (!is_a2dp_sink_instance(d)) {
                continue;
            }
            const auto id = to_upper_ascii(trim_ascii(d.instance_id));
            if (id.empty() || trim_ascii(d.container_id).empty() ||
                (d.driverless ? (!d.service_name.empty() || !d.inf_name.empty())
                              : (trim_ascii(d.service_name).empty() || trim_ascii(d.inf_name).empty())) ||
                !index.emplace(id, &d).second) {
                res.message = "Incomplete or duplicate A2DP binding";
                return false;
            }
        }
        return true;
    };
    DeviceMap before_map, after_map;
    if (!index_sinks(before_devices, before_map) || !index_sinks(after_devices, after_map)) {
        return res;
    }
    if (before_map.empty() || (allowed_instance_id && !before_map.count(allowed_upper))) {
        res.message = "No matching A2DP baseline";
        return res;
    }

    for (const auto& kv : before_map) {
        const auto it = after_map.find(kv.first);
        if (it == after_map.end()) {
            res.unexpected_changes.push_back("A2DP device disappeared: " + kv.second->friendly_name);
            continue;
        }
        const PnpDeviceRecord& before = *kv.second;
        const PnpDeviceRecord& after = *it->second;
        if (!equals_icase(before.container_id, after.container_id)) {
            res.unexpected_changes.push_back("A2DP container changed: " + before.friendly_name);
        } else if (kv.first == allowed_upper) {
            continue;
        } else if (!equals_icase(before.service_name, after.service_name) ||
            !equals_icase(before.inf_name, after.inf_name)) {
            res.unexpected_changes.push_back(
                "Control device binding changed: " + before.friendly_name + " (" +
                before.service_name + "/" + before.inf_name + " -> " +
                after.service_name + "/" + after.inf_name + ")");
        }
    }

    for (const auto& kv : after_map) {
        if (before_map.find(kv.first) == before_map.end()) {
            res.unexpected_changes.push_back("Unexpected A2DP sink appeared: " + kv.second->friendly_name);
        }
    }

    res.isolated = res.unexpected_changes.empty();
    res.message = res.isolated
        ? "All checked A2DP bindings match the baseline"
        : "A2DP topology or binding changed";
    return res;
}

RestorePlan verify_switch_and_plan_restore(
    const std::vector<PnpDeviceRecord>& baseline,
    const std::vector<PnpDeviceRecord>& current,
    size_t baseline_index,
    const std::string& expected_inf) {
    RestorePlan failure;
    const auto inf = to_upper_ascii(expected_inf);
    if (!baseline_index || baseline_index > baseline.size() || inf.size() < 8 ||
        inf.rfind("OEM", 0) != 0 || inf.find_first_not_of("0123456789", 3) != inf.size() - 4 ||
        inf.compare(inf.size() - 4, 4, ".INF") != 0) {
        failure.message = "Expected a 1-based baseline index and a published oemN.inf name";
        return failure;
    }
    const auto& saved = baseline[baseline_index - 1];
    if (!is_a2dp_sink_instance(saved) || !saved.present ||
        classify_binding(saved, kProjectService) != BindingKind::MicrosoftInbox) {
        failure.message = "Baseline target must be a present Microsoft A2DP sink";
        return failure;
    }
    const auto isolation = verify_post_operation_isolation(baseline, current, saved.instance_id);
    if (!isolation.isolated) {
        failure.message = isolation.message;
        return failure;
    }
    const TargetSelector selector{saved.instance_id, saved.container_id};
    const auto target = resolve_a2dp_target(current, selector);
    if (target.status != ResolveStatus::Resolved || !target.device.present ||
        classify_binding(target.device, kProjectService) != BindingKind::CustomDriver ||
        !equals_icase(target.device.inf_name, inf)) {
        failure.message = "Target does not have the expected project service and published INF";
        return failure;
    }
    for (const auto& other : baseline) {
        if (!other.present || !is_a2dp_sink_instance(other) ||
            equals_icase(other.container_id, saved.container_id) ||
            classify_binding(other, kProjectService) != BindingKind::MicrosoftInbox) continue;
        const auto control = resolve_a2dp_target(current, {other.instance_id, other.container_id});
        if (control.status == ResolveStatus::Resolved && control.device.present) {
            return plan_restore_to_baseline(current, baseline, selector, kProjectService);
        }
    }
    failure.message = "No separate Microsoft control sink was present in both snapshots";
    return failure;
}

std::string serialize_baseline(const std::vector<PnpDeviceRecord>& devices) {
    std::ostringstream oss;
    oss << kBaselineHeader << '\n';
    for (const auto& d : devices) {
        oss << sanitize_field(d.instance_id) << '\t'
            << sanitize_field(d.container_id) << '\t'
            << sanitize_field(d.friendly_name) << '\t'
            << sanitize_field(d.service_name) << '\t'
            << sanitize_field(d.inf_name) << '\t'
            << (d.present ? "1" : "0") << '\t';
        for (size_t i = 0; i < d.hardware_ids.size(); ++i) {
            if (i > 0u) {
                oss << ';';
            }
            oss << sanitize_field(d.hardware_ids[i]);
        }
        oss << '\n';
    }
    return oss.str();
}

bool parse_baseline(
    const std::string& text,
    std::vector<PnpDeviceRecord>& out_devices,
    std::string& error) {
    out_devices.clear();
    error.clear();

    std::istringstream iss(text);
    std::string line;
    if (!std::getline(iss, line)) {
        error = "Empty baseline file";
        return false;
    }
    if (trim_ascii(line) != kBaselineHeader) {
        error = "Unsupported baseline header";
        return false;
    }

    size_t line_no = 1;
    while (std::getline(iss, line)) {
        ++line_no;
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty()) {
            continue;
        }
        const auto fields = split_char(line, '\t');
        if (fields.size() != 7u) {
            error = "Malformed baseline record at line " + std::to_string(line_no);
            out_devices.clear();
            return false;
        }
        PnpDeviceRecord rec;
        rec.instance_id = fields[0];
        rec.container_id = fields[1];
        rec.friendly_name = fields[2];
        rec.service_name = fields[3];
        rec.inf_name = fields[4];
        if (fields[5] != "0" && fields[5] != "1") {
            error = "Invalid present flag at line " + std::to_string(line_no);
            out_devices.clear();
            return false;
        }
        rec.present = (fields[5] == "1");
        if (!fields[6].empty()) {
            for (const auto& hw : split_char(fields[6], ';')) {
                if (!hw.empty()) {
                    rec.hardware_ids.push_back(hw);
                }
            }
        }
        out_devices.push_back(std::move(rec));
    }
    return true;
}

uint64_t sink_address(const std::string& instance_id) {
    // The last part is "&<12 hex digits>_C00000000".
    const size_t start = instance_id.rfind('&');
    if (start == std::string::npos || instance_id.size() < start + 14u || instance_id[start + 13u] != '_') return 0;
    const std::string hex = instance_id.substr(start + 1u, 12u);
    if (hex.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) return 0;
    return std::stoull(hex, nullptr, 16);
}

std::string classify_hardware_id_shape(const std::string& hardware_id) {
    const std::string upper = to_upper_ascii(hardware_id);
    const size_t vid_pos = upper.find("VID&");
    const size_t pid_pos = upper.find("_PID&");
    if (vid_pos != std::string::npos && pid_pos != std::string::npos && pid_pos > vid_pos + 4u) {
        const std::string vid = upper.substr(vid_pos + 4u, pid_pos - (vid_pos + 4u));
        size_t pid_end = pid_pos + 5u;
        while (pid_end < upper.size() && std::isxdigit(static_cast<unsigned char>(upper[pid_end]))) {
            ++pid_end;
        }
        const std::string pid = upper.substr(pid_pos + 5u, pid_end - (pid_pos + 5u));
        return "VID:" + vid + "/PID:" + pid;
    }
    if (upper.find("LOCALMFG") != std::string::npos) {
        return "LOCALMFG";
    }
    if (upper.find(kA2dpSinkServiceUuid) != std::string::npos) {
        return "UUID_110B";
    }
    return "OTHER";
}

std::string sanitize_device_summary(const PnpDeviceRecord& record, size_t index) {
    std::ostringstream oss;
    oss << "#" << index
        << " | Name=" << (record.friendly_name.empty() ? "<unnamed>" : record.friendly_name)
        << " | Present=" << (record.present ? "yes" : "no")
        << " | Service=" << (record.service_name.empty() ? "<none>" : record.service_name)
        << " | Inf=" << (record.inf_name.empty() ? "<none>" : record.inf_name)
        << " | Container=" << redact_container_prefix(record.container_id)
        << " | HwShape=[";
    for (size_t i = 0; i < record.hardware_ids.size(); ++i) {
        if (i > 0u) {
            oss << ',';
        }
        oss << classify_hardware_id_shape(record.hardware_ids[i]);
    }
    oss << "]";
    return oss.str();
}

} // namespace binding

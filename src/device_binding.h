#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace binding {

inline constexpr const char* kA2dpSinkServiceUuid = "{0000110B-0000-1000-8000-00805F9B34FB}";
inline constexpr const char* kMicrosoftA2dpService = "BthA2dp";
inline constexpr const char* kMicrosoftA2dpInf = "microsoft_bluetooth_a2dp_src.inf";
inline constexpr const char* kProjectService = "WindowsHiResBt";
inline constexpr const char* kBthDriverService = "WhbtBth";
inline constexpr const char* kBthDriverInf = "WhbtBth.inf";

enum class BindingKind : uint8_t {
    MicrosoftInbox = 0,
    CustomDriver,
    OtherOrUnknown,
};

enum class ResolveStatus : uint8_t {
    Resolved = 0,
    InvalidSelector,
    NotFound,
    Ambiguous,
    ContainerMismatch,
    NonA2dpService,
    AlreadyInTargetState,
};

struct PnpDeviceRecord {
    std::string instance_id;
    std::string container_id;
    std::string friendly_name;
    std::string service_name;
    std::string inf_name;
    std::vector<std::string> hardware_ids;
    bool present = false;
    bool driverless = false; // Both binding properties are confirmed absent by PnP.
    bool connected = false;  // Live link to this PC. A paired sink stays present while it is away.
};

struct TargetSelector {
    std::string instance_id;
    std::string container_id;
};

struct HardwareIdCollision {
    std::string hardware_id;
    std::vector<std::string> matching_instance_ids;
};

struct ResolutionResult {
    ResolveStatus status = ResolveStatus::InvalidSelector;
    PnpDeviceRecord device{};
    std::string message;
};

struct SwitchPlan {
    ResolveStatus status = ResolveStatus::InvalidSelector;
    std::string target_instance_id;
    std::string target_container_id;
    std::string prior_service;
    std::string prior_inf;
    std::string custom_service;
    bool requires_per_instance_binding = true;
    size_t wildcard_blast_radius = 0; // total 0x110B devices sharing any target HardwareId
    std::vector<std::string> colliding_hardware_ids;
    std::string message;
};

struct RestorePlan {
    ResolveStatus status = ResolveStatus::InvalidSelector;
    std::string target_instance_id;
    std::string target_container_id;
    std::string restore_service;
    std::string restore_inf;
    bool can_remove_custom_package = false;
    size_t remaining_custom_instances = 0;
    std::string message;
};

struct IsolationCheckResult {
    bool isolated = false;
    std::vector<std::string> unexpected_changes;
    std::string message;
};

std::string to_upper_ascii(const std::string& text);
bool is_a2dp_sink_instance(const PnpDeviceRecord& record);
BindingKind classify_binding(const PnpDeviceRecord& record, const std::string& custom_service);

ResolutionResult resolve_a2dp_target(
    const std::vector<PnpDeviceRecord>& devices,
    const TargetSelector& selector);

std::vector<HardwareIdCollision> find_hardware_id_collisions(
    const std::vector<PnpDeviceRecord>& devices);

SwitchPlan plan_switch_to_custom(
    const std::vector<PnpDeviceRecord>& devices,
    const TargetSelector& selector,
    const std::string& custom_service);

RestorePlan plan_restore_to_baseline(
    const std::vector<PnpDeviceRecord>& current_devices,
    const std::vector<PnpDeviceRecord>& baseline_devices,
    const TargetSelector& selector,
    const std::string& custom_service);

RestorePlan verify_switch_and_plan_restore(
    const std::vector<PnpDeviceRecord>& baseline,
    const std::vector<PnpDeviceRecord>& current,
    size_t baseline_index,
    const std::string& expected_inf);

IsolationCheckResult verify_post_operation_isolation(
    const std::vector<PnpDeviceRecord>& before_devices,
    const std::vector<PnpDeviceRecord>& after_devices,
    const std::optional<std::string>& allowed_instance_id); // nullopt checks the full baseline.

std::string serialize_baseline(const std::vector<PnpDeviceRecord>& devices);
bool parse_baseline(
    const std::string& text,
    std::vector<PnpDeviceRecord>& out_devices,
    std::string& error);

// Bluetooth address from a sink instance ID. Returns 0 if the ID has no address.
uint64_t sink_address(const std::string& instance_id);

std::string classify_hardware_id_shape(const std::string& hardware_id);
std::string sanitize_device_summary(const PnpDeviceRecord& record, size_t index);

} // namespace binding

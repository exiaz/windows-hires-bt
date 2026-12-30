#pragma once

#include "device_binding.h"

#include <cstdint>
#include <string>
#include <vector>

namespace whbt {

struct SystemSecurityStatus {
    bool is_elevated = false;
    bool secure_boot_enabled = false;
    bool test_signing_enabled = false;
    bool hvci_enabled = false;
    uint32_t code_integrity_options = 0;

    bool allows_test_signed_drivers() const noexcept {
        return !secure_boot_enabled && test_signing_enabled;
    }
};

struct DriverTransactionEntry {
    std::string device_key;
    std::string instance_id;
    std::string container_id;
    std::string prior_service;
    std::string prior_inf;
    std::string custom_service;
    std::string oem_inf;
    std::string timestamp_utc;
};

struct DriverTransactionManifest {
    static constexpr const char* kHeader = "WHBT_DRIVER_TX_V1";

    std::vector<std::string> staged_oem_infs;
    std::vector<DriverTransactionEntry> switched_devices;

    void record_staged_inf(const std::string& oem_inf);
    void upsert_switched(const DriverTransactionEntry& entry);
    bool remove_switched_by_instance(const std::string& instance_id);
    bool remove_staged_inf(const std::string& oem_inf);
    const DriverTransactionEntry* find_by_instance(const std::string& instance_id) const;
    const DriverTransactionEntry* find_by_device_key(const std::string& device_key) const;

    std::string serialize() const;
    bool parse(const std::string& text, std::string& error);
    bool load_file(const std::wstring& path, std::string& error);
    bool save_file(const std::wstring& path, std::string& error) const;

    static std::wstring default_manifest_path();
    static std::wstring default_baseline_path();
};

bool verify_binding_change(const std::vector<binding::PnpDeviceRecord>& before,
                           const std::vector<binding::PnpDeviceRecord>& after,
                           const binding::TargetSelector& target, const std::string& service,
                           const std::string& inf, std::string& error);

// Queries Windows elevation, UEFI Secure Boot, Code Integrity / Test Signing, and HVCI state (read-only).
SystemSecurityStatus query_system_security_status();

// Checks whether the staged INF directory contains WhbtBth.inf/.sys/.cat and whether Windows
// code-integrity policy permits loading it (WHQL trusted OR test-signing enabled with Secure Boot off).
bool validate_driver_package_for_system(
    const std::wstring& inf_path,
    const SystemSecurityStatus& security,
    bool& out_authenticode_trusted,
    std::string& out_reason);

// Resolves a single 0x110B A2DP sink strictly by stable device_key (or explicit instance/container).
binding::ResolutionResult resolve_target_by_device_key(
    const std::vector<binding::PnpDeviceRecord>& devices,
    const std::string& device_key);

// Helper for current UTC ISO-8601 timestamp.
std::string current_utc_iso8601();

} // namespace whbt

#define UNICODE
#define WIN32_LEAN_AND_MEAN
#include "device_binding.h"
#include "device_prefs.h"
#include "driver_transaction.h"
#include "pnp_probe_win.h"

#include <winsock2.h>
#include <windows.h>
#include <winioctl.h>
#include <bluetoothapis.h>
#include <bthdef.h>
#include <bthioctl.h>
#include <cfgmgr32.h>
#include <newdev.h>
#include <setupapi.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::wstring widen_utf8(const std::string& text) {
    if (text.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (needed <= 1) return {};
    std::wstring out(static_cast<size_t>(needed - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, out.data(), needed);
    return out;
}

std::string narrow_utf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) return {};
    std::string out(static_cast<size_t>(needed - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, out.data(), needed, nullptr, nullptr);
    return out;
}

bool save_baseline_file(const std::wstring& path,
                        const std::vector<binding::PnpDeviceRecord>& devices,
                        std::string& error) {
    try {
        const std::filesystem::path p(path);
        if (p.has_parent_path()) {
            std::filesystem::create_directories(p.parent_path());
        }
        const std::wstring tmp = path + L".tmp";
        {
            std::ofstream out(std::filesystem::path(tmp), std::ios::binary | std::ios::trunc);
            if (!out.is_open()) {
                error = "Failed opening baseline file for write";
                return false;
            }
            const std::string data = binding::serialize_baseline(devices);
            out.write(data.data(), static_cast<std::streamsize>(data.size()));
            out.flush();
            if (!out) {
                error = "Failed writing baseline data";
                return false;
            }
        }
        if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            DeleteFileW(tmp.c_str());
            error = "Failed committing baseline file";
            return false;
        }
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool load_baseline_file(const std::wstring& path,
                        std::vector<binding::PnpDeviceRecord>& devices,
                        std::string& error) {
    std::ifstream in(std::filesystem::path(path), std::ios::binary);
    if (!in.is_open()) {
        error = "Baseline file not found";
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    return binding::parse_baseline(ss.str(), devices, error);
}

bool stage_inf_in_driver_store(const std::wstring& inf_path, std::string& out_oem_inf, std::string& error) {
    wchar_t dest_buf[MAX_PATH]{};
    PWSTR file_part = nullptr;
    if (!SetupCopyOEMInfW(
            inf_path.c_str(),
            nullptr,
            SPOST_PATH,
            SP_COPY_NEWER_OR_SAME,
            dest_buf,
            ARRAYSIZE(dest_buf),
            nullptr,
            &file_part)) {
        error = "SetupCopyOEMInfW failed (Win32 error " + std::to_string(GetLastError()) + ")";
        return false;
    }
    out_oem_inf = narrow_utf8(file_part ? std::wstring(file_part) : std::filesystem::path(dest_buf).filename().wstring());
    return !out_oem_inf.empty();
}

bool install_single_inf_on_instance(const std::wstring& instance_id,
                                    const std::wstring& inf_full_path,
                                    DWORD driver_list_type,
                                    bool& out_reboot_required,
                                    std::string& error) {
    out_reboot_required = false;
    HDEVINFO dev_set = SetupDiCreateDeviceInfoList(nullptr, nullptr);
    if (dev_set == INVALID_HANDLE_VALUE) {
        error = "SetupDiCreateDeviceInfoList failed (error " + std::to_string(GetLastError()) + ")";
        return false;
    }

    SP_DEVINFO_DATA dev{};
    dev.cbSize = sizeof(dev);
    if (!SetupDiOpenDeviceInfoW(dev_set, instance_id.c_str(), nullptr, 0, &dev)) {
        error = "SetupDiOpenDeviceInfoW failed (error " + std::to_string(GetLastError()) + ")";
        SetupDiDestroyDeviceInfoList(dev_set);
        return false;
    }

    SP_DEVINSTALL_PARAMS_W params{};
    params.cbSize = sizeof(params);
    if (!SetupDiGetDeviceInstallParamsW(dev_set, &dev, &params)) {
        error = "SetupDiGetDeviceInstallParamsW failed (error " + std::to_string(GetLastError()) + ")";
        SetupDiDestroyDeviceInfoList(dev_set);
        return false;
    }

    if (inf_full_path.size() >= ARRAYSIZE(params.DriverPath)) {
        error = "Driver INF path exceeds MAX_PATH";
        SetupDiDestroyDeviceInfoList(dev_set);
        return false;
    }

    params.Flags |= DI_ENUMSINGLEINF | DI_QUIETINSTALL;
    wcscpy_s(params.DriverPath, inf_full_path.c_str());

    if (!SetupDiSetDeviceInstallParamsW(dev_set, &dev, &params)) {
        error = "SetupDiSetDeviceInstallParamsW failed (error " + std::to_string(GetLastError()) + ")";
        SetupDiDestroyDeviceInfoList(dev_set);
        return false;
    }

    if (!SetupDiBuildDriverInfoList(dev_set, &dev, driver_list_type)) {
        error = "SetupDiBuildDriverInfoList failed (error " + std::to_string(GetLastError()) + ")";
        SetupDiDestroyDeviceInfoList(dev_set);
        return false;
    }

    SP_DRVINFO_DATA_W selected{};
    selected.cbSize = sizeof(selected);
    if (!SetupDiEnumDriverInfoW(dev_set, &dev, driver_list_type, 0, &selected)) {
        error = "No matching driver node found in specified INF (error " + std::to_string(GetLastError()) + ")";
        SetupDiDestroyDeviceInfoList(dev_set);
        return false;
    }

    SP_DRVINFO_DATA_W extra{};
    extra.cbSize = sizeof(extra);
    if (SetupDiEnumDriverInfoW(dev_set, &dev, driver_list_type, 1, &extra) ||
        GetLastError() != ERROR_NO_MORE_ITEMS) {
        error = "Refusing ambiguous INF with multiple driver nodes";
        SetupDiDestroyDeviceInfoList(dev_set);
        return false;
    }

    BOOL reboot = FALSE;
    const BOOL ok = DiInstallDevice(nullptr, dev_set, &dev, &selected, DIIDFLAG_NOFINISHINSTALLUI, &reboot);
    const DWORD last_err = GetLastError();
    SetupDiDestroyDeviceInfoList(dev_set);

    if (!ok) {
        error = "DiInstallDevice failed (error " + std::to_string(last_err) + ")";
        return false;
    }
    out_reboot_required = (reboot != FALSE);
    return true;
}

bool sink_connected(const binding::PnpDeviceRecord& sink) {
    std::vector<binding::PnpDeviceRecord> one{sink};
    one[0].connected = false;
    binding::mark_connected_sinks(one);
    return one[0].connected;
}

// Windows cannot replace the driver of a connected headset without a restart.
// Drops the link of this one headset, as the Disconnect button in Windows does. Pairing stays.
bool disconnect_sink(const binding::PnpDeviceRecord& sink) {
    if (!sink_connected(sink)) return true;
    BTH_ADDR address = binding::sink_address(sink.instance_id);
    BLUETOOTH_FIND_RADIO_PARAMS params{sizeof(params)};
    HANDLE radio = nullptr;
    const HBLUETOOTH_RADIO_FIND find = BluetoothFindFirstRadio(&params, &radio);
    if (!find) return false;
    do {
        DWORD bytes = 0;
        (void)DeviceIoControl(radio, IOCTL_BTH_DISCONNECT_DEVICE, &address, sizeof(address),
                              nullptr, 0, &bytes, nullptr);
        CloseHandle(radio);
    } while (BluetoothFindNextRadio(find, &radio));
    BluetoothFindRadioClose(find);
    for (int i = 0; i < 20; ++i) {
        Sleep(250);
        if (!sink_connected(sink)) {
            Sleep(2000); // Windows closes the audio endpoint after the link is gone.
            return true;
        }
    }
    return false;
}

std::wstring windows_inf_full_path(const std::string& inf_name) {
    wchar_t win_dir[MAX_PATH]{};
    const UINT len = GetWindowsDirectoryW(win_dir, ARRAYSIZE(win_dir));
    if (len == 0 || len >= ARRAYSIZE(win_dir) - 8) return {};
    return std::wstring(win_dir, len) + L"\\INF\\" + widen_utf8(inf_name);
}

bool restore_instance_to_inf(const std::string& instance_id,
                             const std::string& restore_inf_name,
                             bool& out_reboot,
                             std::string& error) {
    const std::string inf = restore_inf_name.empty() ? std::string(binding::kMicrosoftA2dpInf) : restore_inf_name;
    const std::wstring full_inf = windows_inf_full_path(inf);
    if (full_inf.empty()) {
        error = "Failed resolving Windows INF directory";
        return false;
    }
    // Prefer SPDIT_COMPATDRIVER for inbox Microsoft BthA2dp; fall back to SPDIT_CLASSDRIVER if needed.
    if (install_single_inf_on_instance(widen_utf8(instance_id), full_inf, SPDIT_COMPATDRIVER, out_reboot, error)) {
        return true;
    }
    return install_single_inf_on_instance(widen_utf8(instance_id), full_inf, SPDIT_CLASSDRIVER, out_reboot, error);
}

bool is_project_package(const std::wstring& path) {
    // Any class: packages staged before 0.1.5 used Bluetooth, and recovery must still remove them.
    HINF inf = SetupOpenInfFileW(path.c_str(), nullptr, INF_STYLE_WIN4, nullptr);
    if (inf == INVALID_HANDLE_VALUE) return false;
    INFCONTEXT line{};
    wchar_t service[MAX_PATH]{};
    const bool valid = SetupFindFirstLineW(inf, L"BthProfile.NT.Services", L"AddService", &line) &&
        SetupGetStringFieldW(&line, 1, service, ARRAYSIZE(service), nullptr) &&
        _wcsicmp(service, L"WhbtBth") == 0;
    SetupCloseInfFile(inf);
    return valid;
}

bool verified_restore(const std::vector<binding::PnpDeviceRecord>& before,
                      const binding::TargetSelector& target, bool tracked, std::string& error) {
    const auto current = binding::resolve_a2dp_target(before, target);
    if (current.status != binding::ResolveStatus::Resolved) {
        error = current.message;
        return false;
    }
    const auto kind = binding::classify_binding(current.device, binding::kBthDriverService);
    if (kind == binding::BindingKind::MicrosoftInbox) return true;
    if (!(tracked && current.device.driverless) && kind != binding::BindingKind::CustomDriver &&
        binding::classify_binding(current.device, binding::kProjectService) != binding::BindingKind::CustomDriver) {
        error = "Refusing to replace an unrelated binding";
        return false;
    }
    bool reboot = false;
    if (!restore_instance_to_inf(target.instance_id, binding::kMicrosoftA2dpInf, reboot, error)) return false;
    if (reboot) {
        error = "Restart Windows and retry recovery to verify the binding";
        return false;
    }
    std::vector<binding::PnpDeviceRecord> after;
    return binding::enumerate_a2dp_sinks_readonly(after, error) &&
        whbt::verify_binding_change(before, after, target, binding::kMicrosoftA2dpService,
                                   binding::kMicrosoftA2dpInf, error);
}

void print_usage() {
    std::fprintf(
        stderr,
        "Windows Audio Control — Standalone Per-Instance Driver & Recovery Tool\n"
        "Usage: whbt_driver_ctl <command> [options]\n"
        "Commands:\n"
        "  status [--manifest PATH]\n"
        "      Read-only system security, Driver Store, and A2DP (0x110B) summary.\n"
        "  save-baseline <PATH>\n"
        "      Save read-only Bluetooth A2DP (0x110B) PnP baseline.\n"
        "  verify-baseline <PATH>\n"
        "      Verify current A2DP bindings match a saved baseline (read-only).\n"
        "  plan-switch (--device-key KEY | --instance ID --container GUID)\n"
        "      Dry-run per-instance switch plan (read-only).\n"
        "  stage-driver --inf <PATH> [--manifest PATH]\n"
        "      Stage WhbtBth.inf in Driver Store without binding any device (Admin, guarded).\n"
        "  switch (--device-key KEY | --instance ID --container GUID) --inf <PATH> [--manifest PATH]\n"
        "      Transactionally bind WhbtBth to ONE 0x110B A2DP sink instance (Admin, guarded).\n"
        "      A connected headset is disconnected for a few seconds. This ends an active call on it.\n"
        "  restore (--device-key KEY | --instance ID) [--manifest PATH]\n"
        "      Restore ONE 0x110B instance back to Microsoft inbox BthA2dp (Admin).\n"
        "  restore-all [--manifest PATH] [--remove-package]\n"
        "      Restore all WhbtBth-bound 0x110B instances to Microsoft BthA2dp (Admin).\n");
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        print_usage();
        return 1;
    }

    const std::string cmd = argv[1];
    std::string device_key;
    std::string instance_id;
    std::string container_id;
    std::wstring inf_path;
    std::wstring manifest_path = whbt::DriverTransactionManifest::default_manifest_path();
    bool remove_package = false;

    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--device-key" && i + 1 < argc) {
            device_key = argv[++i];
        } else if (arg == "--instance" && i + 1 < argc) {
            instance_id = argv[++i];
        } else if (arg == "--container" && i + 1 < argc) {
            container_id = argv[++i];
        } else if (arg == "--inf" && i + 1 < argc) {
            inf_path = widen_utf8(argv[++i]);
        } else if (arg == "--manifest" && i + 1 < argc) {
            manifest_path = widen_utf8(argv[++i]);
        } else if (arg == "--remove-package") {
            remove_package = true;
        } else if (arg == "--help" || arg == "-h") {
            print_usage();
            return 0;
        }
    }

    if (cmd == "status") {
        const auto sec = whbt::query_system_security_status();
        std::vector<binding::PnpDeviceRecord> devices;
        std::string err;
        if (!binding::enumerate_a2dp_sinks_readonly(devices, err)) {
            std::fprintf(stderr, "Error enumerating A2DP sinks: %s\n", err.c_str());
            return 1;
        }

        whbt::DriverTransactionManifest manifest;
        std::string mf_err;
        const bool has_manifest = manifest.load_file(manifest_path, mf_err);
        if (!has_manifest && !mf_err.empty()) {
            std::fprintf(stderr, "%s\n", mf_err.c_str());
            return 1;
        }

        size_t inbox_count = 0;
        size_t custom_count = 0;
        size_t other_count = 0;
        for (const auto& d : devices) {
            if (binding::classify_binding(d, binding::kBthDriverService) == binding::BindingKind::CustomDriver ||
                binding::classify_binding(d, binding::kProjectService) == binding::BindingKind::CustomDriver) {
                ++custom_count;
            } else if (binding::classify_binding(d, binding::kBthDriverService) == binding::BindingKind::MicrosoftInbox) {
                ++inbox_count;
            } else {
                ++other_count;
            }
        }

        std::printf("elevated=%u\n", sec.is_elevated ? 1u : 0u);
        std::printf("secure_boot=%u\n", sec.secure_boot_enabled ? 1u : 0u);
        std::printf("test_signing=%u\n", sec.test_signing_enabled ? 1u : 0u);
        std::printf("hvci=%u\n", sec.hvci_enabled ? 1u : 0u);
        std::printf("allows_test_signed_driver=%u\n", sec.allows_test_signed_drivers() ? 1u : 0u);
        std::printf("a2dp_sinks_total=%zu\n", devices.size());
        std::printf("a2dp_sinks_microsoft=%zu\n", inbox_count);
        std::printf("a2dp_sinks_custom=%zu\n", custom_count);
        std::printf("a2dp_sinks_other=%zu\n", other_count);
        std::printf("manifest_present=%u\n", has_manifest ? 1u : 0u);
        std::printf("staged_oem_packages=%zu\n", manifest.staged_oem_infs.size());
        std::printf("tracked_switched_instances=%zu\n", manifest.switched_devices.size());
        for (size_t i = 0; i < devices.size(); ++i) {
            std::printf("sink[%zu]=%s | key=%s\n",
                        i + 1u,
                        binding::sanitize_device_summary(devices[i], i + 1u).c_str(),
                        whbt::make_device_key(devices[i].instance_id, devices[i].container_id).c_str());
        }
        return 0;
    }

    if (cmd == "save-baseline") {
        if (argc < 3) {
            print_usage();
            return 1;
        }
        std::vector<binding::PnpDeviceRecord> devices;
        std::string err;
        if (!binding::enumerate_a2dp_sinks_readonly(devices, err)) {
            std::fprintf(stderr, "Error: %s\n", err.c_str());
            return 1;
        }
        if (!save_baseline_file(widen_utf8(argv[2]), devices, err)) {
            std::fprintf(stderr, "Error saving baseline: %s\n", err.c_str());
            return 1;
        }
        std::printf("Saved read-only A2DP baseline (%zu instances) to %s\n", devices.size(), argv[2]);
        return 0;
    }

    if (cmd == "verify-baseline") {
        if (argc < 3) {
            print_usage();
            return 1;
        }
        std::vector<binding::PnpDeviceRecord> baseline, current;
        std::string err;
        if (!load_baseline_file(widen_utf8(argv[2]), baseline, err)) {
            std::fprintf(stderr, "Error loading baseline: %s\n", err.c_str());
            return 1;
        }
        if (!binding::enumerate_a2dp_sinks_readonly(current, err)) {
            std::fprintf(stderr, "Error enumerating current devices: %s\n", err.c_str());
            return 1;
        }
        const auto check = binding::verify_post_operation_isolation(baseline, current, std::nullopt);
        std::printf("Baseline verify: %s (%s)\n", check.isolated ? "MATCHED" : "MISMATCH", check.message.c_str());
        return check.isolated ? 0 : 2;
    }

    if (cmd == "plan-switch") {
        std::vector<binding::PnpDeviceRecord> devices;
        std::string err;
        if (!binding::enumerate_a2dp_sinks_readonly(devices, err)) {
            std::fprintf(stderr, "Error: %s\n", err.c_str());
            return 1;
        }
        binding::ResolutionResult resolved{};
        if (!device_key.empty()) {
            resolved = whbt::resolve_target_by_device_key(devices, device_key);
        } else {
            resolved = binding::resolve_a2dp_target(devices, {instance_id, container_id});
        }
        if (resolved.status != binding::ResolveStatus::Resolved) {
            std::fprintf(stderr, "Resolution failed: %s\n", resolved.message.c_str());
            return 2;
        }
        const auto plan = binding::plan_switch_to_custom(
            devices,
            {resolved.device.instance_id, resolved.device.container_id},
            binding::kBthDriverService);
        std::printf("Plan status=%u | prior=%s/%s | target_service=%s | per_instance=%u | wildcard_blast_radius=%zu | %s\n",
                    static_cast<unsigned int>(plan.status),
                    plan.prior_service.c_str(),
                    plan.prior_inf.c_str(),
                    plan.custom_service.c_str(),
                    plan.requires_per_instance_binding ? 1u : 0u,
                    plan.wildcard_blast_radius,
                    plan.message.c_str());
        return plan.status == binding::ResolveStatus::Resolved ? 0 : 2;
    }

    if (cmd != "stage-driver" && cmd != "switch" && cmd != "restore" && cmd != "restore-all") {
        print_usage();
        return 1;
    }
    const auto sec = whbt::query_system_security_status();
    if (!sec.is_elevated) {
        std::fprintf(stderr, "Administrator elevation is required for driver operations.\n");
        return 5;
    }
    // The one-shot CLI holds this handle until process exit, including rollback.
    const HANDLE transaction = CreateMutexW(nullptr, FALSE, L"Global\\WindowsHiResBtDriverTransaction");
    if (!transaction || GetLastError() == ERROR_ALREADY_EXISTS) {
        std::fprintf(stderr, "Cannot acquire exclusive driver transaction.\n");
        return 1;
    }
    whbt::DriverTransactionManifest manifest;
    std::string mf_err;
    const bool had_manifest = manifest.load_file(manifest_path, mf_err);
    if (!had_manifest && !mf_err.empty()) {
        std::fprintf(stderr, "Recovery data preserved: %s\n", mf_err.c_str());
        // A damaged record cannot authorize writes or package deletion. Standalone
        // recovery can still verify live project bindings without using the file.
        if (cmd != "restore" && cmd != "restore-all") return 1;
    }
    const bool recovery_data_unavailable = !had_manifest && !mf_err.empty();
    if (cmd == "stage-driver" || cmd == "switch") {
        bool trusted = false;
        std::string reason;
        if (!whbt::validate_driver_package_for_system(inf_path, sec, trusted, reason)) {
            std::fprintf(stderr, "%s\n", reason.c_str());
            return 3;
        }
        if (!is_project_package(inf_path)) {
            std::fprintf(stderr, "Expected the WhbtBth Bluetooth driver package.\n");
            return 1;
        }
    }
    if (cmd == "stage-driver") {
        std::string oem_inf;
        std::string stage_err;
        if (!stage_inf_in_driver_store(inf_path, oem_inf, stage_err)) {
            std::fprintf(stderr, "Failed staging driver INF: %s\n", stage_err.c_str());
            return 1;
        }
        manifest.record_staged_inf(oem_inf);
        if (!manifest.save_file(manifest_path, mf_err)) {
            std::fprintf(stderr, "Warning: staged %s but failed saving manifest: %s\n",
                         oem_inf.c_str(), mf_err.c_str());
            return 1;
        }
        std::printf("Staged %s in Windows Driver Store (no device bindings changed).\n", oem_inf.c_str());
        return 0;
    }

    if (cmd == "switch") {

        std::vector<binding::PnpDeviceRecord> before;
        std::string err;
        if (!binding::enumerate_a2dp_sinks_readonly(before, err)) {
            std::fprintf(stderr, "Error enumerating A2DP sinks: %s\n", err.c_str());
            return 1;
        }

        binding::ResolutionResult resolved{};
        if (!device_key.empty()) {
            resolved = whbt::resolve_target_by_device_key(before, device_key);
        } else {
            resolved = binding::resolve_a2dp_target(before, {instance_id, container_id});
        }
        if (resolved.status != binding::ResolveStatus::Resolved) {
            std::fprintf(stderr, "Cannot switch target: %s\n", resolved.message.c_str());
            return 2;
        }

        const auto plan = binding::plan_switch_to_custom(
            before,
            {resolved.device.instance_id, resolved.device.container_id},
            binding::kBthDriverService);
        if (plan.status != binding::ResolveStatus::Resolved) {
            std::fprintf(stderr, "Switch plan rejected: %s\n", plan.message.c_str());
            return 2;
        }

        // Persist pre-switch baseline if one does not already exist.
        const std::wstring baseline_path = whbt::DriverTransactionManifest::default_baseline_path();
        if (!std::filesystem::exists(std::filesystem::path(baseline_path))) {
            if (!save_baseline_file(baseline_path, before, err)) {
                std::fprintf(stderr, "Failed saving pre-switch baseline: %s\n", err.c_str());
                return 1;
            }
        }

        std::string oem_inf;
        if (!stage_inf_in_driver_store(inf_path, oem_inf, err)) {
            std::fprintf(stderr, "Failed staging driver INF: %s\n", err.c_str());
            return 1;
        }

        manifest.record_staged_inf(oem_inf);

        whbt::DriverTransactionEntry tx{};
        tx.device_key = whbt::make_device_key(resolved.device.instance_id, resolved.device.container_id);
        tx.instance_id = resolved.device.instance_id;
        tx.container_id = resolved.device.container_id;
        tx.prior_service = plan.prior_service;
        tx.prior_inf = plan.prior_inf.empty() ? std::string(binding::kMicrosoftA2dpInf) : plan.prior_inf;
        tx.custom_service = binding::kBthDriverService;
        tx.oem_inf = oem_inf;
        tx.timestamp_utc = whbt::current_utc_iso8601();
        manifest.upsert_switched(tx);
        if (!manifest.save_file(manifest_path, mf_err)) {
            std::fprintf(stderr, "Failed writing transaction manifest before switch: %s\n", mf_err.c_str());
            return 1;
        }

        if (!disconnect_sink(resolved.device)) {
            std::fprintf(stderr, "Could not disconnect the headset. Windows can require a restart.\n");
        }
        const std::wstring staged_full_inf = windows_inf_full_path(oem_inf);
        bool reboot_req = false;
        if (!install_single_inf_on_instance(widen_utf8(tx.instance_id), staged_full_inf,
                                            SPDIT_CLASSDRIVER, reboot_req, err)) {
            std::fprintf(stderr, "Switch failed. Recovery record retained: %s\n", err.c_str());
            return 1;
        }
        if (reboot_req) {
            std::fprintf(stderr, "Restart Windows before verifying the new driver. "
                                 "To avoid the restart, turn off the headset before the switch.\n");
            return 6;
        }
        const binding::TargetSelector target{tx.instance_id, tx.container_id};
        std::vector<binding::PnpDeviceRecord> after;
        if (!binding::enumerate_a2dp_sinks_readonly(after, err)) {
            std::fprintf(stderr, "Switch unverified. Recovery record retained: %s\n", err.c_str());
            return 1;
        }
        if (!whbt::verify_binding_change(before, after, target, tx.custom_service, oem_inf, err)) {
            std::fprintf(stderr, "Switch verification failed: %s\n", err.c_str());
            if (!verified_restore(after, target, true, err)) {
                std::fprintf(stderr, "Recovery incomplete: %s\n", err.c_str());
                return 1;
            }
            manifest.remove_switched_by_instance(tx.instance_id);
            if (!manifest.save_file(manifest_path, mf_err)) {
                std::fprintf(stderr, "%s\n", mf_err.c_str());
                return 1;
            }
            return 4;
        }
        std::printf("Verified one WhbtBth binding (%s) and unchanged control devices.\n", oem_inf.c_str());
        return 0;
    }

    std::vector<binding::PnpDeviceRecord> devices;
    std::string err;
    if (!binding::enumerate_a2dp_sinks_readonly(devices, err)) {
        std::fprintf(stderr, "Cannot enumerate A2DP devices: %s\n", err.c_str());
        return 1;
    }
    const bool all = cmd == "restore-all";
    std::vector<binding::TargetSelector> targets;
    if (!all) {
        const auto resolved = device_key.empty()
            ? binding::resolve_a2dp_target(devices, {instance_id, container_id})
            : whbt::resolve_target_by_device_key(devices, device_key);
        if (resolved.status != binding::ResolveStatus::Resolved) {
            std::fprintf(stderr, "%s\n", resolved.message.c_str());
            return 2;
        }
        targets.push_back({resolved.device.instance_id, resolved.device.container_id});
    } else {
        for (const auto& tx : manifest.switched_devices)
            targets.push_back({tx.instance_id, tx.container_id});
        for (const auto& d : devices) {
            if (!manifest.find_by_instance(d.instance_id) &&
                (binding::classify_binding(d, binding::kBthDriverService) == binding::BindingKind::CustomDriver ||
                 binding::classify_binding(d, binding::kProjectService) == binding::BindingKind::CustomDriver))
                targets.push_back({d.instance_id, d.container_id});
        }
    }

    for (const auto& target : targets) {
        if (!binding::enumerate_a2dp_sinks_readonly(devices, err)) {
            std::fprintf(stderr, "%s\n", err.c_str());
            return 1;
        }
        const auto* tx = manifest.find_by_instance(target.instance_id);
        const auto resolved = binding::resolve_a2dp_target(devices, target);
        if (all && tx && resolved.status == binding::ResolveStatus::NotFound) {
            // A disconnected headset still has a phantom devnode. Only retire an unpaired instance.
            DEVINST dev = 0;
            auto id = widen_utf8(target.instance_id);
            if (CM_Locate_DevNodeW(&dev, id.data(), CM_LOCATE_DEVNODE_PHANTOM) != CR_NO_SUCH_DEVNODE) {
                std::fprintf(stderr, "Cannot confirm removal of a tracked instance.\n");
                return 1;
            }
        } else if ((tx && whbt::make_device_key(target.instance_id, target.container_id) != tx->device_key) ||
                   !verified_restore(devices, target, tx != nullptr, err)) {
            std::fprintf(stderr, "Recovery incomplete. Check target identity and binding: %s\n", err.c_str());
            return 1;
        }
        manifest.remove_switched_by_instance(target.instance_id);
    }

    size_t removed = 0;
    if (all) {
        if (!binding::enumerate_a2dp_sinks_readonly(devices, err)) {
            std::fprintf(stderr, "Final recovery check failed: %s\n", err.c_str());
            return 1;
        }
        for (const auto& d : devices) {
            if ((!d.driverless && (d.service_name.empty() || d.inf_name.empty())) ||
                binding::classify_binding(d, binding::kBthDriverService) == binding::BindingKind::CustomDriver ||
                binding::classify_binding(d, binding::kProjectService) == binding::BindingKind::CustomDriver) {
                std::fprintf(stderr, "Custom or unverified A2DP binding remains. Recovery data retained.\n");
                return 1;
            }
        }
        if (remove_package) {
            if (recovery_data_unavailable) {
                std::fprintf(stderr, "Live recovery complete. Package cleanup blocked until the manifest is repaired.\n");
                return 1;
            }
            for (const auto& oem : manifest.staged_oem_infs) {
                const auto path = windows_inf_full_path(oem);
                if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND)
                    continue;
                if (!is_project_package(path) || !SetupUninstallOEMInfW(widen_utf8(oem).c_str(), 0, nullptr)) {
                    std::fprintf(stderr, "Cannot verify or remove %s. Recovery data retained.\n", oem.c_str());
                    return 1;
                }
                ++removed;
            }
            manifest.staged_oem_infs.clear();
        }
    }

    if (had_manifest) {
        if (manifest.staged_oem_infs.empty() && manifest.switched_devices.empty()) {
            if (!DeleteFileW(manifest_path.c_str())) {
                std::fprintf(stderr, "Could not retire the recovery manifest.\n");
                return 1;
            }
        } else if (!manifest.save_file(manifest_path, mf_err)) {
            std::fprintf(stderr, "%s\n", mf_err.c_str());
            return 1;
        }
    }
    std::printf("Recovery verified for %zu target(s); removed_packages=%zu.\n", targets.size(), removed);
    return 0;
}

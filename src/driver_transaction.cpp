#include "driver_transaction.h"

#include "device_prefs.h"

#include <windows.h>
#include <softpub.h>
#include <wintrust.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace whbt {
namespace {

struct SystemCodeIntegrityInfo {
    ULONG length;
    ULONG options;
};

constexpr ULONG kSystemCodeIntegrityInformation = 103u;
constexpr ULONG kCodeIntegrityOptionTestSign = 0x00000002u;

using NtQuerySystemInformationFn = LONG(NTAPI*)(ULONG, PVOID, ULONG, PULONG);

bool equals_icase(const std::string& a, const std::string& b) {
    return binding::to_upper_ascii(a) == binding::to_upper_ascii(b);
}

std::string sanitize_tsv(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '\t' || c == '\r' || c == '\n') {
            out.push_back(' ');
        } else {
            out.push_back(c);
        }
    }
    return out;
}

std::vector<std::string> split_tabs(const std::string& line) {
    std::vector<std::string> parts;
    size_t pos = 0;
    while (pos <= line.size()) {
        const size_t next = line.find('\t', pos);
        if (next == std::string::npos) {
            parts.push_back(line.substr(pos));
            break;
        }
        parts.push_back(line.substr(pos, next - pos));
        pos = next + 1;
    }
    return parts;
}

bool read_reg_dword(HKEY root, const wchar_t* subkey, const wchar_t* value, DWORD& out) {
    DWORD type = 0;
    DWORD data = 0;
    DWORD size = sizeof(data);
    if (RegGetValueW(root, subkey, value, RRF_RT_REG_DWORD, &type, &data, &size) != ERROR_SUCCESS) {
        return false;
    }
    out = data;
    return true;
}

bool verify_file_authenticode_trusted(const std::wstring& path) {
    WINTRUST_FILE_INFO file_info{};
    file_info.cbStruct = sizeof(file_info);
    file_info.pcwszFilePath = path.c_str();

    WINTRUST_DATA trust_data{};
    trust_data.cbStruct = sizeof(trust_data);
    trust_data.dwUIChoice = WTD_UI_NONE;
    trust_data.fdwRevocationChecks = WTD_REVOKE_NONE;
    trust_data.dwUnionChoice = WTD_CHOICE_FILE;
    trust_data.pFile = &file_info;
    trust_data.dwStateAction = WTD_STATEACTION_VERIFY;
    trust_data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL;

    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const LONG status = WinVerifyTrust(nullptr, &action, &trust_data);

    trust_data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(nullptr, &action, &trust_data);
    return status == ERROR_SUCCESS;
}

std::wstring program_data_dir() {
    wchar_t buf[MAX_PATH]{};
    const DWORD len = GetEnvironmentVariableW(L"ProgramData", buf, MAX_PATH);
    if (len > 0 && len < MAX_PATH - 48) {
        return std::wstring(buf, len) + L"\\WindowsHiResBT";
    }
    return L"C:\\ProgramData\\WindowsHiResBT";
}

} // namespace

void DriverTransactionManifest::record_staged_inf(const std::string& oem_inf) {
    if (oem_inf.empty()) return;
    for (const auto& existing : staged_oem_infs) {
        if (equals_icase(existing, oem_inf)) return;
    }
    staged_oem_infs.push_back(oem_inf);
}

void DriverTransactionManifest::upsert_switched(const DriverTransactionEntry& entry) {
    if (entry.instance_id.empty()) return;
    for (auto& existing : switched_devices) {
        if (equals_icase(existing.instance_id, entry.instance_id)) {
            existing = entry;
            return;
        }
    }
    switched_devices.push_back(entry);
}

bool DriverTransactionManifest::remove_switched_by_instance(const std::string& instance_id) {
    const auto it = std::remove_if(
        switched_devices.begin(),
        switched_devices.end(),
        [&](const DriverTransactionEntry& e) { return equals_icase(e.instance_id, instance_id); });
    if (it == switched_devices.end()) return false;
    switched_devices.erase(it, switched_devices.end());
    return true;
}

bool DriverTransactionManifest::remove_staged_inf(const std::string& oem_inf) {
    const auto it = std::remove_if(
        staged_oem_infs.begin(),
        staged_oem_infs.end(),
        [&](const std::string& s) { return equals_icase(s, oem_inf); });
    if (it == staged_oem_infs.end()) return false;
    staged_oem_infs.erase(it, staged_oem_infs.end());
    return true;
}

const DriverTransactionEntry* DriverTransactionManifest::find_by_instance(
    const std::string& instance_id) const {
    for (const auto& e : switched_devices) {
        if (equals_icase(e.instance_id, instance_id)) return &e;
    }
    return nullptr;
}

const DriverTransactionEntry* DriverTransactionManifest::find_by_device_key(
    const std::string& device_key) const {
    for (const auto& e : switched_devices) {
        if (equals_icase(e.device_key, device_key)) return &e;
    }
    return nullptr;
}

std::string DriverTransactionManifest::serialize() const {
    std::ostringstream oss;
    oss << kHeader << "\n";
    for (const auto& oem : staged_oem_infs) {
        oss << "STAGE\t" << sanitize_tsv(oem) << "\n";
    }
    for (const auto& e : switched_devices) {
        oss << "SWITCH\t"
            << sanitize_tsv(e.device_key) << "\t"
            << sanitize_tsv(e.instance_id) << "\t"
            << sanitize_tsv(e.container_id) << "\t"
            << sanitize_tsv(e.prior_service) << "\t"
            << sanitize_tsv(e.prior_inf) << "\t"
            << sanitize_tsv(e.custom_service) << "\t"
            << sanitize_tsv(e.oem_inf) << "\t"
            << sanitize_tsv(e.timestamp_utc) << "\n";
    }
    return oss.str();
}

bool DriverTransactionManifest::parse(const std::string& text, std::string& error) {
    error.clear();
    DriverTransactionManifest parsed;
    if (text.find('\0') != std::string::npos || text.empty() || text.back() != '\n') {
        error = "Invalid or truncated driver transaction manifest";
        return false;
    }

    std::istringstream iss(text);
    std::string line;
    if (!std::getline(iss, line)) {
        error = "Empty driver transaction manifest";
        return false;
    }
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line != kHeader) {
        error = "Unsupported driver transaction manifest header";
        return false;
    }

    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        const auto cols = split_tabs(line);
        if (cols[0] == "STAGE") {
            const auto name = cols.size() == 2 ? binding::to_upper_ascii(cols[1]) : std::string{};
            if (name.size() < 8 || name.compare(0, 3, "OEM") != 0 ||
                name.substr(name.size() - 4) != ".INF" ||
                name.find_first_not_of("0123456789", 3) != name.size() - 4) {
                error = "Malformed STAGE line in driver transaction manifest";
                return false;
            }
            parsed.record_staged_inf(cols[1]);
        } else if (cols[0] == "SWITCH") {
            if (cols.size() != 9 || cols[1].empty() || cols[2].empty()) {
                error = "Malformed SWITCH line in driver transaction manifest";
                return false;
            }
            DriverTransactionEntry e{};
            e.device_key = cols[1];
            e.instance_id = cols[2];
            e.container_id = cols[3];
            e.prior_service = cols[4];
            e.prior_inf = cols[5];
            e.custom_service = cols[6];
            e.oem_inf = cols[7];
            e.timestamp_utc = cols[8];
            binding::PnpDeviceRecord device{};
            device.instance_id = e.instance_id;
            if (!binding::is_a2dp_sink_instance(device) || e.container_id.empty() || e.timestamp_utc.empty() ||
                e.device_key != make_device_key(e.instance_id, e.container_id) ||
                !equals_icase(e.prior_service, binding::kMicrosoftA2dpService) ||
                !equals_icase(e.prior_inf, binding::kMicrosoftA2dpInf) ||
                !equals_icase(e.custom_service, binding::kBthDriverService) ||
                parsed.find_by_instance(e.instance_id) ||
                std::none_of(parsed.staged_oem_infs.begin(), parsed.staged_oem_infs.end(),
                             [&](const auto& inf) { return equals_icase(inf, e.oem_inf); })) {
                error = "Inconsistent SWITCH record in driver transaction manifest";
                return false;
            }
            parsed.upsert_switched(e);
        } else {
            error = "Unknown record type in driver transaction manifest";
            return false;
        }
    }
    *this = std::move(parsed);
    return true;
}

bool DriverTransactionManifest::load_file(const std::wstring& path, std::string& error) {
    error.clear();
    std::ifstream in(std::filesystem::path(path), std::ios::binary);
    if (!in.is_open()) {
        std::error_code ec;
        if (std::filesystem::exists(path, ec) || ec) error = "Cannot open driver transaction manifest";
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    if (!ss || in.bad()) {
        error = "Cannot read driver transaction manifest";
        return false;
    }
    return parse(ss.str(), error);
}

bool DriverTransactionManifest::save_file(const std::wstring& path, std::string& error) const {
    error.clear();
    try {
        const std::filesystem::path target(path);
        if (target.has_parent_path()) {
            std::filesystem::create_directories(target.parent_path());
        }
        const auto data = serialize();
        const std::wstring tmp_path = path + L".tmp";
        HANDLE out = CreateFileW(tmp_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
        if (out == INVALID_HANDLE_VALUE) {
            error = "Failed opening temporary manifest file for write";
            return false;
        }
        DWORD written = 0;
        const bool saved = data.size() <= MAXDWORD &&
            WriteFile(out, data.data(), static_cast<DWORD>(data.size()), &written, nullptr) &&
            written == data.size() && FlushFileBuffers(out);
        if (!CloseHandle(out) || !saved) {
            DeleteFileW(tmp_path.c_str());
            error = "Failed flushing temporary manifest file";
            return false;
        }
        if (!MoveFileExW(tmp_path.c_str(), path.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            DeleteFileW(tmp_path.c_str());
            error = "Failed committing manifest file atomically";
            return false;
        }
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

std::wstring DriverTransactionManifest::default_manifest_path() {
    return program_data_dir() + L"\\driver-transactions.tsv";
}

std::wstring DriverTransactionManifest::default_baseline_path() {
    return program_data_dir() + L"\\baseline-preinstall.tsv";
}

bool verify_binding_change(const std::vector<binding::PnpDeviceRecord>& before,
                           const std::vector<binding::PnpDeviceRecord>& after,
                           const binding::TargetSelector& target, const std::string& service,
                           const std::string& inf, std::string& error) {
    const auto isolation = binding::verify_post_operation_isolation(before, after, target.instance_id);
    if (!isolation.isolated) {
        error = isolation.message;
        return false;
    }
    const auto resolved = binding::resolve_a2dp_target(after, target);
    if (resolved.status != binding::ResolveStatus::Resolved ||
        !equals_icase(resolved.device.service_name, service) || !equals_icase(resolved.device.inf_name, inf)) {
        error = "Target service or INF does not match the requested binding";
        return false;
    }
    return true;
}

SystemSecurityStatus query_system_security_status() {
    SystemSecurityStatus st{};

    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        TOKEN_ELEVATION elev{};
        DWORD size = sizeof(elev);
        if (GetTokenInformation(token, TokenElevation, &elev, size, &size)) {
            st.is_elevated = (elev.TokenIsElevated != 0);
        }
        CloseHandle(token);
    }

    DWORD sb = 0;
    if (read_reg_dword(HKEY_LOCAL_MACHINE,
                       L"SYSTEM\\CurrentControlSet\\Control\\SecureBoot\\State",
                       L"UEFISecureBootEnabled", sb)) {
        st.secure_boot_enabled = (sb != 0);
    }

    DWORD hvci = 0;
    if (read_reg_dword(HKEY_LOCAL_MACHINE,
                       L"SYSTEM\\CurrentControlSet\\Control\\DeviceGuard\\Scenarios\\HypervisorEnforcedCodeIntegrity",
                       L"Enabled", hvci)) {
        st.hvci_enabled = (hvci != 0);
    }

    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (ntdll) {
        const auto query_fn = reinterpret_cast<NtQuerySystemInformationFn>(
            GetProcAddress(ntdll, "NtQuerySystemInformation"));
        if (query_fn) {
            SystemCodeIntegrityInfo ci{};
            ci.length = sizeof(ci);
            ULONG ret_len = 0;
            if (query_fn(kSystemCodeIntegrityInformation, &ci, sizeof(ci), &ret_len) == 0) {
                st.code_integrity_options = ci.options;
                st.test_signing_enabled = ((ci.options & kCodeIntegrityOptionTestSign) != 0);
            }
        }
    }

    return st;
}

bool validate_driver_package_for_system(
    const std::wstring& inf_path,
    const SystemSecurityStatus& security,
    bool& out_authenticode_trusted,
    std::string& out_reason) {
    out_authenticode_trusted = false;
    out_reason.clear();

    if (inf_path.empty()) {
        out_reason = "Driver INF path is empty.";
        return false;
    }

    std::error_code ec;
    const std::filesystem::path inf(inf_path);
    if (!std::filesystem::is_regular_file(inf, ec)) {
        out_reason = "Driver INF file was not found.";
        return false;
    }
    const std::filesystem::path dir = inf.parent_path();
    const std::filesystem::path sys_path = dir / L"WhbtBth.sys";
    const std::filesystem::path cat_path = dir / L"WhbtBth.cat";
    if (!std::filesystem::is_regular_file(sys_path, ec)) {
        out_reason = "Driver binary WhbtBth.sys is missing next to WhbtBth.inf.";
        return false;
    }
    if (!std::filesystem::is_regular_file(cat_path, ec)) {
        out_reason = "Driver catalog WhbtBth.cat is missing next to WhbtBth.inf.";
        return false;
    }

    const bool sys_trusted = verify_file_authenticode_trusted(sys_path.wstring());
    const bool cat_trusted = verify_file_authenticode_trusted(cat_path.wstring());
    out_authenticode_trusted = (sys_trusted && cat_trusted);

    if (out_authenticode_trusted) {
        out_reason = "Driver package has a trusted Authenticode signature.";
        return true;
    }

    if (security.allows_test_signed_drivers()) {
        out_reason = "System has Test Signing enabled with Secure Boot off (lab mode).";
        return true;
    }

    if (security.secure_boot_enabled) {
        out_reason =
            "Blocked for safety: UEFI Secure Boot is enabled and WhbtBth.sys is not Microsoft WHQL/attestation signed. "
            "Windows would reject the driver with Code 52. Test in Win11-BT-Lab VM with Test Signing enabled, "
            "or use a Microsoft-signed release build.";
    } else {
        out_reason =
            "Blocked for safety: Windows Test Signing is disabled and WhbtBth.sys is not Microsoft WHQL/attestation signed. "
            "Switching on this system would fail with Code 52.";
    }
    return false;
}

binding::ResolutionResult resolve_target_by_device_key(
    const std::vector<binding::PnpDeviceRecord>& devices,
    const std::string& device_key) {
    binding::ResolutionResult res{};
    if (device_key.empty()) {
        res.status = binding::ResolveStatus::InvalidSelector;
        res.message = "Device key is empty.";
        return res;
    }

    std::vector<binding::PnpDeviceRecord> matches;
    for (const auto& d : devices) {
        if (!binding::is_a2dp_sink_instance(d)) continue;
        if (equals_icase(make_device_key(d.instance_id, d.container_id), device_key)) {
            matches.push_back(d);
        }
    }

    if (matches.empty()) {
        res.status = binding::ResolveStatus::NotFound;
        res.message = "No Bluetooth A2DP (0x110B) sink matched the requested device key.";
        return res;
    }
    if (matches.size() > 1u) {
        res.status = binding::ResolveStatus::Ambiguous;
        res.message = "Multiple Bluetooth A2DP sinks matched the requested device key.";
        return res;
    }

    const binding::TargetSelector sel{matches[0].instance_id, matches[0].container_id};
    return binding::resolve_a2dp_target(devices, sel);
}

std::string current_utc_iso8601() {
    SYSTEMTIME st{};
    GetSystemTime(&st);
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%04u-%02u-%02uT%02u:%02u:%02uZ",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

} // namespace whbt

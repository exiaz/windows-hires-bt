#include "pnp_probe_win.h"

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <bluetoothapis.h>
#include <initguid.h>
#include <cfgmgr32.h>
#include <devpkey.h>

#include <algorithm>
#include <cstdio>
#include <vector>

namespace binding {
namespace {

std::string wide_to_utf8(const wchar_t* wstr, size_t len) {
    if (wstr == nullptr || len == 0u) {
        return {};
    }
    const int needed = WideCharToMultiByte(
        CP_UTF8, 0, wstr, static_cast<int>(len), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, wstr, static_cast<int>(len), out.data(), needed, nullptr, nullptr);
    return out;
}

std::string wide_to_utf8(const std::wstring& ws) {
    return wide_to_utf8(ws.c_str(), ws.size());
}

std::string read_string_prop(DEVINST devinst, const DEVPROPKEY& key, bool* absent = nullptr) {
    DEVPROPTYPE type = DEVPROP_TYPE_EMPTY;
    ULONG bytes = 0;
    CONFIGRET cr = CM_Get_DevNode_PropertyW(devinst, &key, &type, nullptr, &bytes, 0);
    if (absent) *absent = cr == CR_NO_SUCH_VALUE;
    if (cr != CR_BUFFER_SMALL || bytes == 0u || type != DEVPROP_TYPE_STRING) {
        return {};
    }
    std::vector<wchar_t> buf(bytes / sizeof(wchar_t) + 1u, L'\0');
    cr = CM_Get_DevNode_PropertyW(
        devinst, &key, &type, reinterpret_cast<PBYTE>(buf.data()), &bytes, 0);
    if (cr != CR_SUCCESS) {
        return {};
    }
    const size_t chars = wcsnlen(buf.data(), buf.size());
    return wide_to_utf8(buf.data(), chars);
}

std::vector<std::string> read_string_list_prop(DEVINST devinst, const DEVPROPKEY& key) {
    DEVPROPTYPE type = DEVPROP_TYPE_EMPTY;
    ULONG bytes = 0;
    CONFIGRET cr = CM_Get_DevNode_PropertyW(devinst, &key, &type, nullptr, &bytes, 0);
    if (cr != CR_BUFFER_SMALL || bytes == 0u || type != DEVPROP_TYPE_STRING_LIST) {
        return {};
    }
    std::vector<wchar_t> buf(bytes / sizeof(wchar_t) + 2u, L'\0');
    cr = CM_Get_DevNode_PropertyW(
        devinst, &key, &type, reinterpret_cast<PBYTE>(buf.data()), &bytes, 0);
    if (cr != CR_SUCCESS) {
        return {};
    }
    std::vector<std::string> out;
    const wchar_t* p = buf.data();
    const wchar_t* end = buf.data() + buf.size();
    while (p < end && *p != L'\0') {
        const size_t len = wcsnlen(p, static_cast<size_t>(end - p));
        if (len > 0u) {
            out.push_back(wide_to_utf8(p, len));
        }
        p += len + 1u;
    }
    return out;
}

std::string read_guid_prop(DEVINST devinst, const DEVPROPKEY& key) {
    DEVPROPTYPE type = DEVPROP_TYPE_EMPTY;
    GUID guid{};
    ULONG bytes = sizeof(guid);
    const CONFIGRET cr = CM_Get_DevNode_PropertyW(
        devinst, &key, &type, reinterpret_cast<PBYTE>(&guid), &bytes, 0);
    if (cr != CR_SUCCESS || type != DEVPROP_TYPE_GUID) {
        return {};
    }
    char text[40];
    std::snprintf(
        text,
        sizeof(text),
        "{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
        static_cast<unsigned long>(guid.Data1),
        static_cast<unsigned int>(guid.Data2),
        static_cast<unsigned int>(guid.Data3),
        guid.Data4[0], guid.Data4[1], guid.Data4[2], guid.Data4[3],
        guid.Data4[4], guid.Data4[5], guid.Data4[6], guid.Data4[7]);
    return text;
}

} // namespace

bool enumerate_a2dp_sinks_readonly(
    std::vector<PnpDeviceRecord>& out_devices,
    std::string& error) {
    out_devices.clear();
    error.clear();

    ULONG list_chars = 0;
    CONFIGRET cr = CM_Get_Device_ID_List_SizeW(
        &list_chars, L"BTHENUM", CM_GETIDLIST_FILTER_ENUMERATOR);
    if (cr != CR_SUCCESS) {
        error = "CM_Get_Device_ID_List_SizeW failed with CONFIGRET " + std::to_string(cr);
        return false;
    }
    if (list_chars <= 1u) {
        return true;
    }

    std::vector<wchar_t> id_list(list_chars + 2u, L'\0');
    cr = CM_Get_Device_ID_ListW(
        L"BTHENUM", id_list.data(), list_chars, CM_GETIDLIST_FILTER_ENUMERATOR);
    if (cr != CR_SUCCESS) {
        error = "CM_Get_Device_ID_ListW failed with CONFIGRET " + std::to_string(cr);
        return false;
    }

    const wchar_t* p = id_list.data();
    const wchar_t* end = id_list.data() + id_list.size();
    while (p < end && *p != L'\0') {
        const size_t len = wcsnlen(p, static_cast<size_t>(end - p));
        const std::wstring wid(p, len);
        p += len + 1u;

        const std::string id_utf8 = wide_to_utf8(wid);
        if (to_upper_ascii(id_utf8).find(kA2dpSinkServiceUuid) == std::string::npos) {
            continue;
        }

        DEVINST devinst = 0;
        const CONFIGRET loc = CM_Locate_DevNodeW(
            &devinst, const_cast<DEVINSTID_W>(wid.c_str()), CM_LOCATE_DEVNODE_PHANTOM);
        if (loc != CR_SUCCESS) {
            // A partial list cannot prove isolation or that recovery has finished.
            out_devices.clear();
            error = "Cannot inspect an enumerated A2DP sink (CONFIGRET " + std::to_string(loc) + ")";
            return false;
        }

        ULONG status_flags = 0;
        ULONG problem = 0;
        const bool present =
            (CM_Get_DevNode_Status(&status_flags, &problem, devinst, 0) == CR_SUCCESS);

        PnpDeviceRecord rec;
        rec.instance_id = id_utf8;
        rec.container_id = read_guid_prop(devinst, DEVPKEY_Device_ContainerId);
        rec.friendly_name = read_string_prop(devinst, DEVPKEY_Device_FriendlyName);
        if (rec.friendly_name.empty()) {
            rec.friendly_name = read_string_prop(devinst, DEVPKEY_Device_DeviceDesc);
        }
        bool no_service = false, no_inf = false;
        rec.service_name = read_string_prop(devinst, DEVPKEY_Device_Service, &no_service);
        rec.inf_name = read_string_prop(devinst, DEVPKEY_Device_DriverInfPath, &no_inf);
        rec.driverless = no_service && no_inf;
        rec.hardware_ids = read_string_list_prop(devinst, DEVPKEY_Device_HardwareIds);
        rec.present = present;

        out_devices.push_back(std::move(rec));
    }

    std::sort(out_devices.begin(), out_devices.end(),
        [](const PnpDeviceRecord& a, const PnpDeviceRecord& b) {
            if (a.friendly_name != b.friendly_name) {
                return a.friendly_name < b.friendly_name;
            }
            return a.instance_id < b.instance_id;
        });

    return true;
}

void mark_connected_sinks(std::vector<PnpDeviceRecord>& devices) {
    BLUETOOTH_DEVICE_SEARCH_PARAMS params{};
    params.dwSize = sizeof(params);
    params.fReturnConnected = TRUE; // Known links only. No inquiry and no paging.
    BLUETOOTH_DEVICE_INFO info{};
    info.dwSize = sizeof(info);
    const HBLUETOOTH_DEVICE_FIND find = BluetoothFindFirstDevice(&params, &info);
    if (!find) return;
    do {
        if (!info.fConnected) continue;
        char address[16];
        std::snprintf(address, sizeof(address), "&%012llX_", static_cast<unsigned long long>(info.Address.ullLong));
        for (auto& d : devices) {
            if (to_upper_ascii(d.instance_id).find(address) != std::string::npos) d.connected = true;
        }
    } while (BluetoothFindNextDevice(find, &info));
    BluetoothFindDeviceClose(find);
}

} // namespace binding

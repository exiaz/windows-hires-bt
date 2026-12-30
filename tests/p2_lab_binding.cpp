// Manual VirtualBox integration test. No external device IDs or packages are accepted.
#define UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cfgmgr32.h>
#include <setupapi.h>
#include <newdev.h>
#include <swdevice.h>
#include <initguid.h>
#include <devpkey.h>

#include <cstdio>
#include <cwchar>
#include <string>

namespace {

// These two inbox HID models use null services. Both fixtures get the same IDs.
constexpr wchar_t hardware[] = L"WHBTLAB\\BindingFixture\0";
constexpr wchar_t compatible[] = L"HID\\VID_045E&UP:FFF4_U:0001\0HID_DEVICE_UP:000D_U:000F\0";
constexpr wchar_t first[] = L"bthoob.inf";
constexpr wchar_t second[] = L"heat.inf";

struct DeviceSet {
    HDEVINFO value = SetupDiCreateDeviceInfoList(nullptr, nullptr);
    SP_DEVINFO_DATA dev{};

    bool open(PCWSTR id) {
        if (_wcsicmp(id, L"SWD\\WHBTLAB\\Target") && _wcsicmp(id, L"SWD\\WHBTLAB\\Control")) return false;
        dev.cbSize = sizeof(dev);
        if (value == INVALID_HANDLE_VALUE || !SetupDiOpenDeviceInfoW(value, id, nullptr, 0, &dev)) return false;
        wchar_t ids[ARRAYSIZE(hardware)]{};
        DWORD type{}, size{};
        return SetupDiGetDeviceRegistryPropertyW(value, &dev, SPDRP_HARDWAREID, &type,
            reinterpret_cast<PBYTE>(ids), sizeof(ids), &size) && type == REG_MULTI_SZ &&
            size == sizeof(hardware) && !wmemcmp(ids, hardware, ARRAYSIZE(hardware));
    }

    ~DeviceSet() { if (value != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(value); }
};

bool in_lab() {
    wchar_t name[MAX_COMPUTERNAME_LENGTH + 1]{}, model[128]{};
    DWORD chars = ARRAYSIZE(name), bytes = sizeof(model);
    return GetComputerNameW(name, &chars) && !_wcsicmp(name, L"Win11-BT-Lab") &&
        RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS",
            L"SystemProductName", RRF_RT_REG_SZ, nullptr, model, &bytes) == ERROR_SUCCESS &&
        !_wcsicmp(model, L"VirtualBox");
}

struct Fixture {
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HSWDEVICE handle = nullptr;
    wchar_t id[MAX_DEVICE_ID_LEN]{};
    HRESULT result = E_PENDING;

    static void WINAPI created(HSWDEVICE, HRESULT hr, void* context, PCWSTR instance) {
        auto& self = *static_cast<Fixture*>(context);
        self.result = hr;
        if (SUCCEEDED(hr) && instance && wcslen(instance) < ARRAYSIZE(self.id)) {
            wcscpy_s(self.id, instance);
        }
        SetEvent(self.ready);
    }

    bool create(PCWSTR label) {
        if (!ready) return false;
        SW_DEVICE_CREATE_INFO info{};
        info.cbSize = sizeof(info);
        info.pszInstanceId = label;
        info.pszzHardwareIds = hardware;
        info.pszzCompatibleIds = compatible;
        info.pszDeviceDescription = L"Windows Hi-res BT lab fixture";
        info.CapabilityFlags = SWDeviceCapabilitiesSilentInstall | SWDeviceCapabilitiesDriverRequired;
        const HRESULT hr = SwDeviceCreate(L"WHBTLAB", L"HTREE\\ROOT\\0", &info, 0, nullptr,
            created, this, &handle);
        if (FAILED(hr) || WaitForSingleObject(ready, 15000) != WAIT_OBJECT_0) {
            close();
            std::printf("Fixture enumeration failed: %08lX\n", static_cast<DWORD>(hr));
            return false;
        }
        if (FAILED(result) || _wcsicmp(id, (std::wstring(L"SWD\\WHBTLAB\\") + label).c_str())) {
            std::printf("Fixture creation failed: %08lX / %08lX\n",
                static_cast<DWORD>(hr), static_cast<DWORD>(result));
            return false;
        }
        return true;
    }

    bool close() {
        if (!handle) return true;
        SwDeviceClose(handle);
        handle = nullptr;
        // SwDeviceClose only unplugs the fixture. Uninstall its non-present devnode too.
        if (FAILED(result) || !id[0]) return false;
        DEVINST node{};
        for (int i = 0; i < 100; ++i) {
            if (CM_Locate_DevNodeW(&node, id, CM_LOCATE_DEVNODE_NORMAL) == CR_NO_SUCH_DEVNODE) {
                if (CM_Locate_DevNodeW(&node, id, CM_LOCATE_DEVNODE_PHANTOM) == CR_NO_SUCH_DEVNODE) return true;
                DeviceSet set;
                BOOL reboot = FALSE;
                return set.open(id) && DiUninstallDevice(nullptr, set.value, &set.dev, 0, &reboot) && !reboot;
            }
            Sleep(50);
        }
        return false;
    }

    ~Fixture() {
        if (!close()) std::fprintf(stderr, "Fixture cleanup failed.\n");
        if (ready) CloseHandle(ready);
    }
};

std::wstring binding_of(Fixture& device) {
    DEVINST node{};
    if (CM_Locate_DevNodeW(&node, device.id, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) return {};
    wchar_t name[MAX_PATH]{};
    DEVPROPTYPE type{};
    ULONG bytes = sizeof(name);
    if (CM_Get_DevNode_PropertyW(node, &DEVPKEY_Device_DriverInfPath, &type,
        reinterpret_cast<PBYTE>(name), &bytes, 0) != CR_SUCCESS || type != DEVPROP_TYPE_STRING) return {};
    return name;
}

bool verify(Fixture& target, Fixture& control, PCWSTR expected, PCWSTR baseline) {
    for (int i = 0; i < 50; ++i) {
        const auto a = binding_of(target), b = binding_of(control);
        if (!_wcsicmp(a.c_str(), expected) && !_wcsicmp(b.c_str(), baseline)) {
            std::printf("Target=%ls Control=%ls\n", a.c_str(), b.c_str());
            return true;
        }
        if (i == 49 || (!b.empty() && _wcsicmp(b.c_str(), baseline))) {
            std::printf("Unexpected binding: target=%ls control=%ls\n", a.c_str(), b.c_str());
            return false;
        }
        Sleep(100);
    }
    return false;
}

bool install_one(const Fixture& target, PCWSTR inf) {
    DeviceSet set;
    if (!target.handle || !set.open(target.id)) return false;
    auto& dev = set.dev;

    SP_DEVINSTALL_PARAMS_W params{};
    params.cbSize = sizeof(params);
    if (!SetupDiGetDeviceInstallParamsW(set.value, &dev, &params)) return false;
    params.Flags |= DI_ENUMSINGLEINF | DI_QUIETINSTALL;
    const UINT len = GetWindowsDirectoryW(params.DriverPath, ARRAYSIZE(params.DriverPath));
    if (!len || len + 6 + wcslen(inf) >= ARRAYSIZE(params.DriverPath)) return false;
    wcscat_s(params.DriverPath, L"\\INF\\");
    wcscat_s(params.DriverPath, inf);
    if (!SetupDiSetDeviceInstallParamsW(set.value, &dev, &params) ||
        !SetupDiBuildDriverInfoList(set.value, &dev, SPDIT_COMPATDRIVER)) return false;
    SP_DRVINFO_DATA_W selected{}, extra{};
    selected.cbSize = extra.cbSize = sizeof(selected);
    if (!SetupDiEnumDriverInfoW(set.value, &dev, SPDIT_COMPATDRIVER, 0, &selected) ||
        SetupDiEnumDriverInfoW(set.value, &dev, SPDIT_COMPATDRIVER, 1, &extra) ||
        GetLastError() != ERROR_NO_MORE_ITEMS) return false;

    BOOL reboot = FALSE;
    return DiInstallDevice(nullptr, set.value, &dev, &selected, DIIDFLAG_NOFINISHINSTALLUI, &reboot) && !reboot;
}

} // namespace

int main(int argc, char**) {
    if (argc != 1 || !in_lab()) {
        std::fprintf(stderr, "Run only in Win11-BT-Lab on VirtualBox, without arguments.\n");
        return 2;
    }
    Fixture target, control;
    if (!target.create(L"Target") || !control.create(L"Control") || !_wcsicmp(target.id, control.id)) return 1;
    if (!verify(target, control, first, first)) return 1;

    const bool switched = install_one(target, second) && verify(target, control, second, first);
    if (!switched) std::printf("Switch failed (0x%08lX).\n", GetLastError());
    const bool restored = install_one(target, first) && verify(target, control, first, first);
    if (!restored) std::printf("Restore failed (0x%08lX).\n", GetLastError());
    const bool target_removed = target.close();
    const bool control_removed = control.close();
    if (!target_removed || !control_removed) {
        std::fprintf(stderr, "Fixture cleanup failed: target=%d control=%d\n", target_removed, control_removed);
        return 1;
    }
    if (!switched || !restored) return 1;
    std::puts("PASS: one instance switched and restored. Control retained its original INF.");
    return 0;
}

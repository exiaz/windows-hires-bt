// Manual VirtualBox removal orchestrator for Win11-BT-Lab only.
// Tests orderly PnP disable/re-enable, orderly uninstall, and bus surprise
// removal while WindowsHiResBtSvc has a pending WHBT_LAB_TRANSFER in WhbtLab.sys.
#define UNICODE
#define WIN32_LEAN_AND_MEAN
#include "driver_contract.h"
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
constexpr wchar_t kServiceName[] = L"WindowsHiResBtSvc";
constexpr wchar_t kDriverName[] = L"WhbtLab";
constexpr wchar_t kLabHardwareId[] = L"Root\\WhbtOfflineLab\0";
constexpr wchar_t kSurpriseId[] = L"SWD\\WHBTLAB\\Surprise";

bool in_lab() {
    wchar_t name[MAX_COMPUTERNAME_LENGTH + 1]{}, model[128]{};
    DWORD chars = ARRAYSIZE(name), bytes = sizeof(model);
    return GetComputerNameW(name, &chars) && !_wcsicmp(name, L"Win11-BT-Lab") &&
        RegGetValueW(HKEY_LOCAL_MACHINE, LR"(HARDWARE\DESCRIPTION\System\BIOS)",
            L"SystemProductName", RRF_RT_REG_SZ, nullptr, model, &bytes) == ERROR_SUCCESS &&
        !_wcsicmp(model, L"VirtualBox");
}

struct ScHandle {
    SC_HANDLE value = nullptr;
    explicit ScHandle(SC_HANDLE h = nullptr) : value(h) {}
    ~ScHandle() { if (value) CloseServiceHandle(value); }
    explicit operator bool() const { return value != nullptr; }
};

struct DeviceSet {
    HDEVINFO value = SetupDiCreateDeviceInfoList(nullptr, nullptr);
    SP_DEVINFO_DATA dev{};

    bool openChecked(PCWSTR instanceId) {
        dev.cbSize = sizeof(dev);
        if (value == INVALID_HANDLE_VALUE ||
            !SetupDiOpenDeviceInfoW(value, instanceId, nullptr, 0, &dev)) return false;
        wchar_t ids[ARRAYSIZE(kLabHardwareId)]{};
        DWORD type = 0, size = 0;
        return SetupDiGetDeviceRegistryPropertyW(value, &dev, SPDRP_HARDWAREID, &type,
            reinterpret_cast<PBYTE>(ids), sizeof(ids), &size) &&
            type == REG_MULTI_SZ && size == sizeof(kLabHardwareId) &&
            !wmemcmp(ids, kLabHardwareId, ARRAYSIZE(kLabHardwareId));
    }

    ~DeviceSet() { if (value != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(value); }
};

bool verifyHardwareId(DEVINST node) {
    wchar_t ids[ARRAYSIZE(kLabHardwareId)]{};
    DEVPROPTYPE type = 0;
    ULONG size = sizeof(ids);
    return CM_Get_DevNode_PropertyW(node, &DEVPKEY_Device_HardwareIds, &type,
        reinterpret_cast<PBYTE>(ids), &size, 0) == CR_SUCCESS &&
        type == DEVPROP_TYPE_STRING_LIST && size == sizeof(kLabHardwareId) &&
        !wmemcmp(ids, kLabHardwareId, ARRAYSIZE(kLabHardwareId));
}

bool getSingleInterface(std::wstring& ifacePath, std::wstring& instanceId) {
    wchar_t list[1024]{};
    GUID id = WHBT_LAB_INTERFACE;
    if (CM_Get_Device_Interface_ListW(&id, nullptr, list, ARRAYSIZE(list),
            CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS) return false;
    if (!*list || list[wcslen(list) + 1]) return false;
    ifacePath = list;
    wchar_t inst[MAX_DEVICE_ID_LEN]{};
    DEVPROPTYPE type = 0;
    ULONG size = sizeof(inst);
    if (CM_Get_Device_Interface_PropertyW(list, &DEVPKEY_Device_InstanceId, &type,
            reinterpret_cast<PBYTE>(inst), &size, 0) != CR_SUCCESS ||
        type != DEVPROP_TYPE_STRING) return false;
    instanceId = inst;
    return true;
}

bool interfaceCountZero() {
    wchar_t list[256]{};
    GUID id = WHBT_LAB_INTERFACE;
    return CM_Get_Device_Interface_ListW(&id, nullptr, list, ARRAYSIZE(list),
        CM_GET_DEVICE_INTERFACE_LIST_PRESENT) == CR_SUCCESS && !*list;
}

bool waitDriverStopped(SC_HANDLE scm, DWORD timeoutMs = 10000) {
    ScHandle drv(OpenServiceW(scm, kDriverName, SERVICE_QUERY_STATUS));
    if (!drv) return GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST;
    const auto deadline = GetTickCount64() + timeoutMs;
    while (GetTickCount64() < deadline) {
        SERVICE_STATUS_PROCESS st{};
        DWORD needed = 0;
        if (QueryServiceStatusEx(drv.value, SC_STATUS_PROCESS_INFO,
                reinterpret_cast<PBYTE>(&st), sizeof(st), &needed) &&
            st.dwCurrentState == SERVICE_STOPPED) return true;
        Sleep(50);
    }
    return false;
}

bool startAndWaitRunning(SC_HANDLE svc, PCWSTR mode, DWORD timeoutMs = 10000) {
    PCWSTR args[] = {mode};
    if (!StartServiceW(svc, 1, args)) {
        std::fprintf(stderr, "StartService(%ls) failed: %lu\n", mode, GetLastError());
        return false;
    }
    const auto deadline = GetTickCount64() + timeoutMs;
    while (GetTickCount64() < deadline) {
        SERVICE_STATUS_PROCESS st{};
        DWORD needed = 0;
        if (!QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO,
                reinterpret_cast<PBYTE>(&st), sizeof(st), &needed)) return false;
        if (st.dwCurrentState == SERVICE_RUNNING) return true;
        if (st.dwCurrentState == SERVICE_STOPPED) {
            std::fprintf(stderr, "Service(%ls) stopped early: exit=%lu detail=%lu\n",
                         mode, st.dwWin32ExitCode, st.dwServiceSpecificExitCode);
            return false;
        }
        Sleep(10);
    }
    std::fprintf(stderr, "Service(%ls) timed out waiting for RUNNING\n", mode);
    return false;
}

bool waitServiceSuccess(SC_HANDLE svc, PCWSTR mode, DWORD timeoutMs = 15000) {
    const auto deadline = GetTickCount64() + timeoutMs;
    while (GetTickCount64() < deadline) {
        SERVICE_STATUS_PROCESS st{};
        DWORD needed = 0;
        if (!QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO,
                reinterpret_cast<PBYTE>(&st), sizeof(st), &needed)) return false;
        if (st.dwCurrentState == SERVICE_STOPPED) {
            std::printf("%ls stopped: exit=%lu detail=%lu\n",
                        mode, st.dwWin32ExitCode, st.dwServiceSpecificExitCode);
            return st.dwWin32ExitCode == 0 && st.dwServiceSpecificExitCode == 0;
        }
        Sleep(25);
    }
    std::fprintf(stderr, "Service(%ls) timed out waiting for STOPPED\n", mode);
    return false;
}

bool runServiceSync(SC_HANDLE svc, PCWSTR mode) {
    PCWSTR args[] = {mode};
    if (!StartServiceW(svc, 1, args)) {
        std::fprintf(stderr, "StartService(%ls) failed: %lu\n", mode, GetLastError());
        return false;
    }
    return waitServiceSuccess(svc, mode, 30000);
}

bool verifyAdminDenied(const std::wstring& ifacePath) {
    for (DWORD access : {DWORD(GENERIC_READ), DWORD(GENERIC_WRITE),
                         DWORD(GENERIC_READ | GENERIC_WRITE)}) {
        HANDLE h = CreateFileW(ifacePath.c_str(), access,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        const DWORD err = GetLastError();
        if (h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
            return false;
        }
        if (err != ERROR_ACCESS_DENIED) return false;
    }
    return true;
}

int runOrderly() {
    ScHandle scm(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    ScHandle svc(scm ? OpenServiceW(scm.value, kServiceName,
        SERVICE_START | SERVICE_QUERY_STATUS) : nullptr);
    if (!scm || !svc) {
        std::fprintf(stderr, "Failed to open %ls: %lu\n", kServiceName, GetLastError());
        return 1;
    }

    std::wstring ifacePath, instanceId;
    if (!getSingleInterface(ifacePath, instanceId) || _wcsnicmp(instanceId.c_str(), L"ROOT\\", 5) != 0) {
        std::fprintf(stderr, "Expected single present Root\\WhbtOfflineLab interface\n");
        return 1;
    }
    DEVINST node = 0;
    if (CM_Locate_DevNodeW(&node, const_cast<PWSTR>(instanceId.c_str()),
            CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS || !verifyHardwareId(node)) {
        std::fprintf(stderr, "Unexpected target hardware ID for %ls\n", instanceId.c_str());
        return 1;
    }

    // 1. Orderly PnP disable while WHBT_LAB_TRANSFER is pending, then re-enable + allow.
    if (!startAndWaitRunning(svc.value, L"remove-orderly")) return 1;
    CONFIGRET cr = CM_Disable_DevNode(node, 0);
    if (cr != CR_SUCCESS) {
        std::fprintf(stderr, "CM_Disable_DevNode failed: %lu\n", cr);
        return 1;
    }
    if (!waitServiceSuccess(svc.value, L"remove-orderly(disable)")) return 1;
    ULONG devStatus = 0, devProblem = 0;
    if (CM_Get_DevNode_Status(&devStatus, &devProblem, node, 0) != CR_SUCCESS ||
        (devStatus & DN_NEED_RESTART) || devProblem != CM_PROB_DISABLED) {
        std::fprintf(stderr, "Unexpected disabled state: status=0x%lX problem=%lu\n",
                     devStatus, devProblem);
        return 1;
    }
    if (!waitDriverStopped(scm.value)) {
        std::fprintf(stderr, "WhbtLab did not stop after orderly disable\n");
        return 1;
    }

    cr = CM_Enable_DevNode(node, 0);
    if (cr != CR_SUCCESS) {
        std::fprintf(stderr, "CM_Enable_DevNode failed: %lu\n", cr);
        return 1;
    }
    std::wstring reEnabledPath, reEnabledInst;
    bool ready = false;
    for (int i = 0; i < 100; ++i) {
        if (getSingleInterface(reEnabledPath, reEnabledInst) &&
            !_wcsicmp(reEnabledInst.c_str(), instanceId.c_str())) {
            ready = true;
            break;
        }
        Sleep(50);
    }
    if (!ready) {
        std::fprintf(stderr, "Lab interface did not return after enable\n");
        return 1;
    }
    if (!runServiceSync(svc.value, L"allow")) return 1;

    // 2. Orderly full device removal (DiUninstallDevice) while WHBT_LAB_TRANSFER is pending.
    if (!startAndWaitRunning(svc.value, L"remove-orderly")) return 1;
    DeviceSet set;
    if (!set.openChecked(instanceId.c_str())) {
        std::fprintf(stderr, "Failed to open %ls for uninstall\n", instanceId.c_str());
        return 1;
    }
    BOOL reboot = FALSE;
    if (!DiUninstallDevice(nullptr, set.value, &set.dev, 0, &reboot) || reboot) {
        std::fprintf(stderr, "DiUninstallDevice failed: err=%lu reboot=%d\n", GetLastError(), reboot);
        return 1;
    }
    if (!waitServiceSuccess(svc.value, L"remove-orderly(uninstall)")) return 1;
    if (!interfaceCountZero() || !waitDriverStopped(scm.value)) {
        std::fprintf(stderr, "Device or driver remained active after orderly uninstall\n");
        return 1;
    }
    std::puts("PASS: orderly disable/re-enable, recovery allow, and uninstall while transfer pending");
    return 0;
}

struct SurpriseFixture {
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HSWDEVICE handle = nullptr;
    wchar_t id[MAX_DEVICE_ID_LEN]{};
    HRESULT result = E_PENDING;

    static void WINAPI created(HSWDEVICE, HRESULT hr, void* context, PCWSTR instance) {
        auto& self = *static_cast<SurpriseFixture*>(context);
        self.result = hr;
        if (SUCCEEDED(hr) && instance && wcslen(instance) < ARRAYSIZE(self.id)) {
            wcscpy_s(self.id, instance);
        }
        SetEvent(self.ready);
    }

    bool create() {
        if (!ready) return false;
        SW_DEVICE_CREATE_INFO info{};
        info.cbSize = sizeof(info);
        info.pszInstanceId = L"Surprise";
        info.pszzHardwareIds = kLabHardwareId;
        info.pszDeviceDescription = L"Windows Hi-res BT Offline Lab";
        info.CapabilityFlags = SWDeviceCapabilitiesRemovable |
            SWDeviceCapabilitiesSilentInstall | SWDeviceCapabilitiesDriverRequired;
        const HRESULT hr = SwDeviceCreate(L"WHBTLAB", L"HTREE\\ROOT\\0", &info, 0, nullptr,
            created, this, &handle);
        if (FAILED(hr) || WaitForSingleObject(ready, 15000) != WAIT_OBJECT_0 ||
            FAILED(result) || _wcsicmp(id, kSurpriseId) != 0) {
            std::fprintf(stderr, "SwDeviceCreate failed: hr=0x%08lX cb=0x%08lX id=%ls\n",
                         static_cast<DWORD>(hr), static_cast<DWORD>(result), id);
            return false;
        }
        return true;
    }

    void unplug() {
        if (handle) {
            SwDeviceClose(handle);
            handle = nullptr;
        }
    }

    bool cleanupPhantom() {
        unplug();
        if (FAILED(result) || !id[0]) return true;
        DEVINST node = 0;
        for (int i = 0; i < 120; ++i) {
            if (CM_Locate_DevNodeW(&node, id, CM_LOCATE_DEVNODE_NORMAL) == CR_NO_SUCH_DEVNODE) {
                if (CM_Locate_DevNodeW(&node, id, CM_LOCATE_DEVNODE_PHANTOM) == CR_NO_SUCH_DEVNODE)
                    return true;
                DeviceSet set;
                BOOL reboot = FALSE;
                return set.openChecked(id) &&
                    DiUninstallDevice(nullptr, set.value, &set.dev, 0, &reboot) && !reboot;
            }
            Sleep(50);
        }
        return false;
    }

    ~SurpriseFixture() {
        if (!cleanupPhantom()) std::fprintf(stderr, "Surprise fixture cleanup failed\n");
        if (ready) CloseHandle(ready);
    }
};

int runSurprise() {
    ScHandle scm(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    ScHandle svc(scm ? OpenServiceW(scm.value, kServiceName,
        SERVICE_START | SERVICE_QUERY_STATUS) : nullptr);
    if (!scm || !svc) {
        std::fprintf(stderr, "Failed to open %ls: %lu\n", kServiceName, GetLastError());
        return 1;
    }
    if (!interfaceCountZero() || !waitDriverStopped(scm.value)) {
        std::fprintf(stderr, "Expected no active lab device before surprise removal test\n");
        return 1;
    }

    for (int cycle = 1; cycle <= 3; ++cycle) {
        SurpriseFixture fixture;
        if (!fixture.create()) return 1;

        std::wstring ifacePath, instanceId;
        bool started = false;
        for (int i = 0; i < 200; ++i) {
            DEVINST node = 0;
            ULONG st = 0, prob = 0;
            if (CM_Locate_DevNodeW(&node, fixture.id, CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS &&
                CM_Get_DevNode_Status(&st, &prob, node, 0) == CR_SUCCESS &&
                (st & DN_STARTED) && prob == 0 &&
                getSingleInterface(ifacePath, instanceId) &&
                !_wcsicmp(instanceId.c_str(), kSurpriseId)) {
                started = true;
                break;
            }
            Sleep(50);
        }
        if (!started) {
            DEVINST node = 0;
            ULONG st = 0, prob = 0;
            if (CM_Locate_DevNodeW(&node, fixture.id, CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS)
                CM_Get_DevNode_Status(&st, &prob, node, 0);
            std::fprintf(stderr, "Cycle %d: SWD device did not start (status=0x%lX problem=%lu)\n",
                         cycle, st, prob);
            return 1;
        }
        if (!verifyAdminDenied(ifacePath)) {
            std::fprintf(stderr, "Cycle %d: Admin open was not denied on SWD instance\n", cycle);
            return 1;
        }
        if (!startAndWaitRunning(svc.value, L"remove-surprise")) return 1;
        // Unplug the bus device immediately while the service handle is open and transfer is pending.
        fixture.unplug();
        if (!waitServiceSuccess(svc.value, L"remove-surprise")) return 1;
        if (!fixture.cleanupPhantom()) {
            std::fprintf(stderr, "Cycle %d: Phantom cleanup failed\n", cycle);
            return 1;
        }
        if (!interfaceCountZero() || !waitDriverStopped(scm.value)) {
            std::fprintf(stderr, "Cycle %d: Driver remained active after surprise removal\n", cycle);
            return 1;
        }
        std::printf("PASS: surprise removal cycle %d/3\n", cycle);
    }
    std::puts("PASS: 3/3 bus surprise removals with open handle and pending transfer");
    return 0;
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 2 || !in_lab()) {
        std::fprintf(stderr, "Run only in Win11-BT-Lab on VirtualBox with 'orderly' or 'surprise'.\n");
        return 2;
    }
    if (!wcscmp(argv[1], L"orderly")) return runOrderly();
    if (!wcscmp(argv[1], L"surprise")) return runSurprise();
    std::fprintf(stderr, "Unknown mode. Use 'orderly' or 'surprise'.\n");
    return 2;
}

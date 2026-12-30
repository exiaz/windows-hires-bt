// Manual integration probe for the isolated Win11-BT-Lab guest only.
// SCM passes "deny" without the service SID, "allow" or "disconnect" with it.
#define UNICODE
#define WIN32_LEAN_AND_MEAN
#include "offline_driver.h"
#include <cfgmgr32.h>
#include <sddl.h>
#include <cstdio>
#include <cwchar>
#include <thread>

namespace {
wchar_t service[] = L"WindowsHiResBtSvc";
constexpr wchar_t sid[] = L"S-1-5-80-2223793949-1955342621-945377843-1208658334-837086116";

bool in_lab() {
    wchar_t name[MAX_COMPUTERNAME_LENGTH + 1]{}, model[128]{};
    DWORD chars = ARRAYSIZE(name), bytes = sizeof(model);
    return GetComputerNameW(name, &chars) && !_wcsicmp(name, L"Win11-BT-Lab") &&
        RegGetValueW(HKEY_LOCAL_MACHINE, LR"(HARDWARE\DESCRIPTION\System\BIOS)",
            L"SystemProductName", RRF_RT_REG_SZ, nullptr, model, &bytes) == ERROR_SUCCESS &&
        !_wcsicmp(model, L"VirtualBox");
}

bool membership(PCWSTR value, bool expected) {
    PSID id{};
    if (!ConvertStringSidToSidW(value, &id)) return false;
    BOOL member{};
    const bool ok = CheckTokenMembership(nullptr, id, &member) && !!member == expected;
    LocalFree(id);
    return ok;
}

struct File {
    HANDLE handle;
    File(PCWSTR path, DWORD access, DWORD flags = 0) : handle(CreateFileW(path, access,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, flags, nullptr)) {}
    ~File() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
    bool valid() const { return handle != INVALID_HANDLE_VALUE; }
};

DWORD query(HANDLE handle, UINT64& session) {
    auto bytes = whbt::request();
    DWORD returned = 0;
    WHBT_STATUS status{};
    if (!DeviceIoControl(handle, WHBT_QUERY, bytes.data(), sizeof(WHBT_REQUEST),
                         bytes.data(), sizeof(status), &returned, nullptr))
        return 10000 + GetLastError();
    if (!whbt::decode_status(bytes, returned, status) || status.signal_cid) return __LINE__;
    session = status.session;
    return 0;
}

bool rejected(HANDLE handle, DWORD code, whbt::Buffer input, DWORD output, DWORD expected) {
    WHBT_STATUS status{};
    DWORD returned = 0;
    return !DeviceIoControl(handle, code, input.data(), static_cast<DWORD>(input.size()),
                            output ? &status : nullptr, output, &returned, nullptr) &&
           GetLastError() == expected && !returned;
}

// Keep every buffer and event alive until the kernel has returned the request.
struct Operation {
    HANDLE file;
    OVERLAPPED io{};
    whbt::Buffer bytes;
    DWORD result;
    DWORD returned = 0;

    Operation(HANDLE handle, DWORD code, UINT64 session, UINT64 token)
        : file(handle), bytes(whbt::request(session, 0, token)) {
        io.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!io.hEvent) {
            result = GetLastError();
            return;
        }
        const bool queryStatus = code == WHBT_QUERY;
        result = DeviceIoControl(file, code, bytes.data(), sizeof(WHBT_REQUEST),
            queryStatus ? bytes.data() : nullptr, queryStatus ? sizeof(WHBT_STATUS) : 0,
            &returned, &io) ? ERROR_SUCCESS : GetLastError();
    }
    DWORD finish() {
        if (result == ERROR_IO_PENDING) {
            const DWORD wait = WaitForSingleObject(io.hEvent, WHBT_LAB_TIMEOUT_MS + 5000);
            if (wait != WAIT_OBJECT_0) return ERROR_TIMEOUT;
            result = GetOverlappedResult(file, &io, &returned, FALSE) ? ERROR_SUCCESS : GetLastError();
        }
        return result;
    }
    ~Operation() {
        if (result == ERROR_IO_PENDING) {
            CancelIoEx(file, &io);
            if (WaitForSingleObject(io.hEvent, 7000) != WAIT_OBJECT_0) ExitProcess(ERROR_TIMEOUT);
        }
        if (io.hEvent) CloseHandle(io.hEvent);
    }
};

// Return the failing source line to SCM without writing logs or device data.
#define REQUIRE(test) do { if (!(test)) return __LINE__; } while (0)
DWORD asyncProbe(PCWSTR path, SERVICE_STATUS_HANDLE disconnect) {
    File file(path, GENERIC_READ | GENERIC_WRITE, FILE_FLAG_OVERLAPPED);
    REQUIRE(file.valid());
    Operation queryOp(file.handle, WHBT_QUERY, 0, 0);
    WHBT_STATUS status{};
    REQUIRE(queryOp.finish() == ERROR_SUCCESS);
    REQUIRE(whbt::decode_status(queryOp.bytes, queryOp.returned, status));
    const auto session = status.session;
    auto command = [&](DWORD code, UINT64 token) {
        return Operation(file.handle, code, session, token).finish();
    };
    Operation first(file.handle, WHBT_LAB_WAIT, session, 1);
    REQUIRE(first.result == ERROR_IO_PENDING);
    REQUIRE(command(WHBT_LAB_WAIT, 2) == ERROR_BUSY);
    REQUIRE(WaitForSingleObject(first.io.hEvent, 0) == WAIT_TIMEOUT);
    if (disconnect) {
        // End this test service with a live file and no explicit user-mode cancellation.
        SERVICE_STATUS stopped{};
        stopped.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
        stopped.dwCurrentState = SERVICE_STOPPED;
        REQUIRE(SetServiceStatus(disconnect, &stopped));
        ExitProcess(0);
    }
    REQUIRE(command(WHBT_LAB_COMPLETE, 2) == ERROR_NOT_FOUND);
    REQUIRE(command(WHBT_LAB_COMPLETE, 1) == ERROR_SUCCESS);
    REQUIRE(first.finish() == ERROR_SUCCESS && !first.returned);
    REQUIRE(command(WHBT_LAB_WAIT, 1) == ERROR_NOT_FOUND);
    Operation second(file.handle, WHBT_LAB_WAIT, session, 2);
    REQUIRE(second.result == ERROR_IO_PENDING);
    REQUIRE(command(WHBT_LAB_CANCEL, 1) == ERROR_NOT_FOUND);
    REQUIRE(command(WHBT_LAB_CANCEL, 2) == ERROR_SUCCESS);
    REQUIRE(second.finish() == ERROR_OPERATION_ABORTED && !second.returned);
    REQUIRE(command(WHBT_LAB_CANCEL, 2) == ERROR_NOT_FOUND);
    for (UINT64 token = 3; token < 35; ++token) {
        Operation wait(file.handle, WHBT_LAB_WAIT, session, token);
        REQUIRE(wait.result == ERROR_IO_PENDING);
        REQUIRE(CancelIoEx(file.handle, &wait.io));
        REQUIRE(wait.finish() == ERROR_OPERATION_ABORTED && !wait.returned);
    }
    const auto start = GetTickCount64();
    Operation timeout(file.handle, WHBT_LAB_WAIT, session, 35);
    REQUIRE(timeout.result == ERROR_IO_PENDING);
    REQUIRE(timeout.finish() == ERROR_SEM_TIMEOUT && !timeout.returned);
    REQUIRE(GetTickCount64() - start + 50 >= WHBT_LAB_TIMEOUT_MS);
    REQUIRE(command(WHBT_LAB_COMPLETE, 35) == ERROR_NOT_FOUND);

    // The cancellation call may succeed even if the driver wins the race.
    for (UINT64 token = 36; token < 52; ++token) {
        Operation wait(file.handle, WHBT_LAB_WAIT, session, token);
        REQUIRE(wait.result == ERROR_IO_PENDING);
        DWORD cancel = ERROR_SUCCESS;
        std::thread contender([&] {
            if (!CancelIoEx(file.handle, &wait.io)) cancel = GetLastError();
        });
        if (token & 1) SwitchToThread();
        const DWORD release = command(WHBT_LAB_COMPLETE, token);
        contender.join();
        REQUIRE(cancel == ERROR_SUCCESS || cancel == ERROR_NOT_FOUND);
        const DWORD outcome = wait.finish();
        REQUIRE((release == ERROR_SUCCESS && outcome == ERROR_SUCCESS) ||
                (release == ERROR_NOT_FOUND && outcome == ERROR_OPERATION_ABORTED));
        REQUIRE(!wait.returned && command(WHBT_LAB_COMPLETE, token) == ERROR_NOT_FOUND);
    }

    // Observe completion after the final file handle closes, without CancelIoEx.
    HANDLE port = CreateIoCompletionPort(file.handle, nullptr, 1, 1);
    REQUIRE(port);
    Operation closing(file.handle, WHBT_LAB_WAIT, session, 52);
    REQUIRE(closing.result == ERROR_IO_PENDING);
    REQUIRE(CloseHandle(file.handle));
    file.handle = INVALID_HANDLE_VALUE;
    DWORD bytes{};
    ULONG_PTR key{};
    OVERLAPPED* completed{};
    const BOOL ok = GetQueuedCompletionStatus(port, &bytes, &key, &completed, 7000);
    const auto error = GetLastError();
    CloseHandle(port);
    // The file handle is gone. Never free an outstanding OVERLAPPED on a stalled driver.
    if (completed != &closing.io) ExitProcess(ERROR_TIMEOUT);
    closing.result = error;
    REQUIRE(!ok && error == ERROR_OPERATION_ABORTED && !bytes && key == 1);
    return 0;
}

DWORD probe(bool allow, SERVICE_STATUS_HANDLE disconnect = nullptr) {
    REQUIRE(membership(sid, allow));
    wchar_t path[1024]{};
    GUID interfaceId = WHBT_LAB_INTERFACE;
    REQUIRE(CM_Get_Device_Interface_ListW(&interfaceId, nullptr,
        path, ARRAYSIZE(path), CM_GET_DEVICE_INTERFACE_LIST_PRESENT) == CR_SUCCESS);
    REQUIRE(*path && !path[wcslen(path) + 1]);
    constexpr DWORD rw = GENERIC_READ | GENERIC_WRITE;
    if (!allow) {
        for (DWORD access : {DWORD(GENERIC_READ), DWORD(GENERIC_WRITE), rw}) {
            File denied(path, access);
            REQUIRE(!denied.valid() && GetLastError() == ERROR_ACCESS_DENIED);
        }
        return 0;
    }

    if (const auto error = asyncProbe(path, disconnect)) return error;
    UINT64 first{}, second{};
    {
        File file(path, rw);
        REQUIRE(file.valid());
        if (const DWORD error = query(file.handle, first)) return error;
        File busy(path, rw);
        REQUIRE(!busy.valid() && GetLastError() == ERROR_SHARING_VIOLATION);
        auto bad = whbt::request();
        ++bad[0];
        REQUIRE(rejected(file.handle, WHBT_QUERY, bad, sizeof(WHBT_STATUS), ERROR_REVISION_MISMATCH));
        REQUIRE(rejected(file.handle, WHBT_QUERY ^ 0x20u, whbt::request(),
                         sizeof(WHBT_STATUS), ERROR_INVALID_FUNCTION));
        REQUIRE(rejected(file.handle, WHBT_SEND_SIGNAL, whbt::request(first, 0x40, 0, {1, 2}),
                         0, ERROR_NOT_READY));
    }
    {
        File reopened(path, rw);
        REQUIRE(reopened.valid());
        if (const DWORD error = query(reopened.handle, second)) return error;
        REQUIRE(second != first);
        REQUIRE(rejected(reopened.handle, WHBT_CANCEL, whbt::request(first, 0x41, 1),
                         0, ERROR_INVALID_HANDLE));
    }
    File read(path, GENERIC_READ);
    REQUIRE(read.valid());
    if (const DWORD error = query(read.handle, second)) return error;
    REQUIRE(rejected(read.handle, WHBT_CANCEL, whbt::request(second, 0x41, 1),
                     0, ERROR_ACCESS_DENIED));
    return 0;
}

void WINAPI control(DWORD) {}

void WINAPI run(DWORD count, LPWSTR* args) {
    const auto handle = RegisterServiceCtrlHandlerW(service, control);
    if (!handle) return;
    SERVICE_STATUS status{};
    status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    status.dwCurrentState = SERVICE_RUNNING;
    if (!SetServiceStatus(handle, &status)) return;
    DWORD result = ERROR_INVALID_PARAMETER;
    if (count == 2 && membership(L"S-1-5-19", true)) {
        if (!wcscmp(args[1], L"disconnect")) result = probe(true, handle);
        else if (!wcscmp(args[1], L"deny") || !wcscmp(args[1], L"allow"))
            result = probe(!wcscmp(args[1], L"allow"));
    }
    status.dwCurrentState = SERVICE_STOPPED;
    status.dwWin32ExitCode = result ? ERROR_SERVICE_SPECIFIC_ERROR : ERROR_SUCCESS;
    status.dwServiceSpecificExitCode = result;
    SetServiceStatus(handle, &status);
}
}

int wmain(int argc, wchar_t**) {
    if (argc != 1 || !in_lab()) {
        std::fprintf(stderr, "Run only in Win11-BT-Lab on VirtualBox, without arguments.\n");
        return 2;
    }
    SERVICE_TABLE_ENTRYW table[] = {{service, run}, {nullptr, nullptr}};
    if (StartServiceCtrlDispatcherW(table)) return 0;
    if (GetLastError() != ERROR_FAILED_SERVICE_CONTROLLER_CONNECT) return 3;
    const DWORD result = probe(false);
    if (result) std::fprintf(stderr, "Unexpected access or probe failure at line %lu\n", result);
    else std::puts("PASS: interactive read, write and read/write denied");
    return result ? 1 : 0;
}

#include "service_ipc.h"

#include <windows.h>
#include <sddl.h>

#include <algorithm>
#include <cstring>

namespace whbt {
namespace {

constexpr DWORD kPipeBufferSize = sizeof(IpcHeader) + kIpcMaxPayload;
constexpr DWORD kClientIoTimeoutMs = 2000u;

bool overlapped_read_msg(HANDLE pipe, HANDLE stop_event, std::vector<uint8_t>& out, DWORD timeout_ms) {
    out.resize(kPipeBufferSize);
    HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ev) return false;
    OVERLAPPED ov{};
    ov.hEvent = ev;
    DWORD read = 0;
    BOOL ok = ReadFile(pipe, out.data(), static_cast<DWORD>(out.size()), &read, &ov);
    DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    if (err == ERROR_IO_PENDING) {
        HANDLE waits[2] = {ev, stop_event};
        const DWORD w = WaitForMultipleObjects(stop_event ? 2u : 1u, waits, FALSE, timeout_ms);
        if (w != WAIT_OBJECT_0) {
            CancelIoEx(pipe, &ov);
            WaitForSingleObject(ev, 500u);
            CloseHandle(ev);
            return false;
        }
        ok = GetOverlappedResult(pipe, &ov, &read, FALSE);
        err = ok ? ERROR_SUCCESS : GetLastError();
    }
    CloseHandle(ev);
    if (!ok || err != ERROR_SUCCESS) return false;
    out.resize(read);
    return true;
}

bool overlapped_write_msg(HANDLE pipe, HANDLE stop_event, const uint8_t* data, size_t size, DWORD timeout_ms) {
    HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ev) return false;
    OVERLAPPED ov{};
    ov.hEvent = ev;
    DWORD written = 0;
    BOOL ok = WriteFile(pipe, data, static_cast<DWORD>(size), &written, &ov);
    DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    if (err == ERROR_IO_PENDING) {
        HANDLE waits[2] = {ev, stop_event};
        const DWORD w = WaitForMultipleObjects(stop_event ? 2u : 1u, waits, FALSE, timeout_ms);
        if (w != WAIT_OBJECT_0) {
            CancelIoEx(pipe, &ov);
            WaitForSingleObject(ev, 500u);
            CloseHandle(ev);
            return false;
        }
        ok = GetOverlappedResult(pipe, &ov, &written, FALSE);
        err = ok ? ERROR_SUCCESS : GetLastError();
    }
    CloseHandle(ev);
    return ok && err == ERROR_SUCCESS && written == size;
}

HANDLE create_pipe_instance(const std::wstring& pipe_name, PSECURITY_DESCRIPTOR sd) {
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = sd;
    sa.bInheritHandle = FALSE;

    return CreateNamedPipeW(
        pipe_name.c_str(),
        PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        4u,
        kPipeBufferSize,
        kPipeBufferSize,
        kClientIoTimeoutMs,
        &sa);
}

} // namespace

void copy_fixed_str(char* dst, size_t cap, const std::string& src) noexcept {
    if (!dst || cap == 0u) return;
    const size_t n = (std::min)(src.size(), cap - 1u);
    if (n > 0u) std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

std::string read_fixed_str(const char* src, size_t cap) {
    if (!src || cap == 0u) return {};
    size_t len = 0;
    while (len < cap && src[len] != '\0') ++len;
    return std::string(src, len);
}

// ---- ServiceIpcServer -----------------------------------------------------

ServiceIpcServer::~ServiceIpcServer() {
    stop();
}

bool ServiceIpcServer::start(const std::wstring& pipe_name, IpcHandler handler, std::string& error) {
    stop();
    if (pipe_name.empty() || !handler) {
        error = "Invalid IPC pipe name or null handler";
        return false;
    }

    // Create and keep the listening Named Pipe instance open before returning,
    // so clients never race with server startup or hit transient ERROR_FILE_NOT_FOUND.
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            kIpcPipeSddl, SDDL_REVISION_1, &sd, nullptr)) {
        error = "Failed building Named Pipe security descriptor";
        return false;
    }
    HANDLE pipe = create_pipe_instance(pipe_name, sd);
    LocalFree(sd);
    if (pipe == INVALID_HANDLE_VALUE) {
        error = "Failed creating Named Pipe instance (Win32 error " +
                std::to_string(GetLastError()) + ")";
        return false;
    }

    HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ev) {
        CloseHandle(pipe);
        error = "Failed creating IPC stop event";
        return false;
    }

    pipe_name_ = pipe_name;
    handler_ = std::move(handler);
    pipe_handle_ = pipe;
    stop_event_ = ev;
    running_.store(true);
    worker_ = std::thread([this] { worker_loop(); });
    return true;
}

void ServiceIpcServer::stop() {
    if (!running_.exchange(false)) {
        if (pipe_handle_) {
            CloseHandle(static_cast<HANDLE>(pipe_handle_));
            pipe_handle_ = nullptr;
        }
        if (stop_event_) {
            CloseHandle(static_cast<HANDLE>(stop_event_));
            stop_event_ = nullptr;
        }
        return;
    }
    if (stop_event_) {
        SetEvent(static_cast<HANDLE>(stop_event_));
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    if (pipe_handle_) {
        CloseHandle(static_cast<HANDLE>(pipe_handle_));
        pipe_handle_ = nullptr;
    }
    if (stop_event_) {
        CloseHandle(static_cast<HANDLE>(stop_event_));
        stop_event_ = nullptr;
    }
    handler_ = nullptr;
}

void ServiceIpcServer::worker_loop() {
    HANDLE pipe = static_cast<HANDLE>(pipe_handle_);
    HANDLE stop_ev = static_cast<HANDLE>(stop_event_);
    HANDLE connect_ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!connect_ev || !pipe || pipe == INVALID_HANDLE_VALUE) {
        if (connect_ev) CloseHandle(connect_ev);
        running_.store(false);
        return;
    }

    while (running_.load()) {
        ResetEvent(connect_ev);
        OVERLAPPED ov{};
        ov.hEvent = connect_ev;
        BOOL connected = ConnectNamedPipe(pipe, &ov);
        DWORD err = connected ? ERROR_SUCCESS : GetLastError();
        if (!connected && err == ERROR_IO_PENDING) {
            HANDLE waits[2] = {connect_ev, stop_ev};
            const DWORD w = WaitForMultipleObjects(2u, waits, FALSE, INFINITE);
            if (w == WAIT_OBJECT_0) {
                DWORD dummy = 0;
                connected = GetOverlappedResult(pipe, &ov, &dummy, FALSE);
                err = connected ? ERROR_SUCCESS : GetLastError();
            } else {
                CancelIoEx(pipe, &ov);
                WaitForSingleObject(connect_ev, 500u);
                break;
            }
        } else if (!connected && err == ERROR_PIPE_CONNECTED) {
            connected = TRUE;
        }

        if (connected) {
            handle_client(pipe);
            FlushFileBuffers(pipe);
            DisconnectNamedPipe(pipe);
        } else {
            // Reset pipe to listening state if a client connected and disconnected early (ERROR_NO_DATA).
            DisconnectNamedPipe(pipe);
            if (WaitForSingleObject(stop_ev, 10u) == WAIT_OBJECT_0) break;
        }
    }

    CloseHandle(connect_ev);
}

void ServiceIpcServer::handle_client(void* pipe_handle) {
    HANDLE pipe = static_cast<HANDLE>(pipe_handle);
    HANDLE stop_ev = static_cast<HANDLE>(stop_event_);
    std::vector<uint8_t> raw;
    if (!overlapped_read_msg(pipe, stop_ev, raw, kClientIoTimeoutMs)) return;

    IpcHeader resp_hdr{};
    resp_hdr.magic = kIpcMagic;
    resp_hdr.version = kIpcVersion;
    resp_hdr.status = static_cast<uint32_t>(IpcStatus::InvalidRequest);
    std::vector<uint8_t> resp_body;

    if (raw.size() >= sizeof(IpcHeader)) {
        IpcHeader req_hdr{};
        std::memcpy(&req_hdr, raw.data(), sizeof(IpcHeader));
        resp_hdr.cmd = req_hdr.cmd;
        if (req_hdr.magic != kIpcMagic) {
            resp_hdr.status = static_cast<uint32_t>(IpcStatus::InvalidRequest);
        } else if (req_hdr.version != kIpcVersion) {
            resp_hdr.status = static_cast<uint32_t>(IpcStatus::UnsupportedVersion);
        } else if (req_hdr.payload_size > kIpcMaxPayload ||
                   raw.size() != sizeof(IpcHeader) + req_hdr.payload_size) {
            resp_hdr.status = static_cast<uint32_t>(IpcStatus::InvalidRequest);
        } else if (handler_) {
            std::vector<uint8_t> req_body(
                raw.begin() + static_cast<ptrdiff_t>(sizeof(IpcHeader)), raw.end());
            const IpcStatus st = handler_(static_cast<IpcCmd>(req_hdr.cmd), req_body, resp_body);
            if (resp_body.size() > kIpcMaxPayload) {
                resp_body.clear();
                resp_hdr.status = static_cast<uint32_t>(IpcStatus::Failed);
            } else {
                resp_hdr.status = static_cast<uint32_t>(st);
                resp_hdr.payload_size = static_cast<uint32_t>(resp_body.size());
            }
        }
    }

    std::vector<uint8_t> wire(sizeof(IpcHeader) + resp_body.size());
    std::memcpy(wire.data(), &resp_hdr, sizeof(IpcHeader));
    if (!resp_body.empty()) {
        std::memcpy(wire.data() + sizeof(IpcHeader), resp_body.data(), resp_body.size());
    }
    (void)overlapped_write_msg(pipe, stop_ev, wire.data(), wire.size(), kClientIoTimeoutMs);
}

// ---- ServiceIpcClient -----------------------------------------------------

ServiceIpcClient::ServiceIpcClient(std::wstring pipe_name)
    : pipe_name_(std::move(pipe_name)) {}

bool ServiceIpcClient::call(IpcCmd cmd, const void* req, size_t req_size,
                            std::vector<uint8_t>& resp, IpcStatus& out_status,
                            uint32_t timeout_ms) const {
    out_status = IpcStatus::Failed;
    resp.clear();
    if ((req == nullptr && req_size > 0u) || req_size > kIpcMaxPayload) {
        out_status = IpcStatus::InvalidRequest;
        return false;
    }

    const ULONGLONG deadline = GetTickCount64() + timeout_ms;
    HANDLE pipe = INVALID_HANDLE_VALUE;
    for (;;) {
        pipe = CreateFileW(
            pipe_name_.c_str(),
            GENERIC_READ | GENERIC_WRITE,
            0u,
            nullptr,
            OPEN_EXISTING,
            SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
            nullptr);
        if (pipe != INVALID_HANDLE_VALUE) break;
        const DWORD err = GetLastError();
        if (err != ERROR_PIPE_BUSY) {
            out_status = (err == ERROR_ACCESS_DENIED) ? IpcStatus::Denied : IpcStatus::NotReady;
            return false;
        }
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) {
            out_status = IpcStatus::Busy;
            return false;
        }
        (void)WaitNamedPipeW(pipe_name_.c_str(), static_cast<DWORD>(deadline - now));
    }

    DWORD mode = PIPE_READMODE_MESSAGE;
    if (!SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr)) {
        CloseHandle(pipe);
        return false;
    }

    std::vector<uint8_t> wire_in(sizeof(IpcHeader) + req_size);
    IpcHeader hdr{};
    hdr.magic = kIpcMagic;
    hdr.version = kIpcVersion;
    hdr.cmd = static_cast<uint16_t>(cmd);
    hdr.payload_size = static_cast<uint32_t>(req_size);
    std::memcpy(wire_in.data(), &hdr, sizeof(IpcHeader));
    if (req_size > 0u) {
        std::memcpy(wire_in.data() + sizeof(IpcHeader), req, req_size);
    }

    std::vector<uint8_t> wire_out(kPipeBufferSize);
    DWORD bytes_read = 0;
    const BOOL ok = TransactNamedPipe(
        pipe,
        wire_in.data(), static_cast<DWORD>(wire_in.size()),
        wire_out.data(), static_cast<DWORD>(wire_out.size()),
        &bytes_read, nullptr);
    CloseHandle(pipe);
    if (!ok || bytes_read < sizeof(IpcHeader)) {
        return false;
    }

    IpcHeader rhdr{};
    std::memcpy(&rhdr, wire_out.data(), sizeof(IpcHeader));
    if (rhdr.magic != kIpcMagic || rhdr.version != kIpcVersion ||
        rhdr.payload_size > kIpcMaxPayload ||
        bytes_read != sizeof(IpcHeader) + rhdr.payload_size) {
        return false;
    }

    out_status = static_cast<IpcStatus>(rhdr.status);
    resp.assign(wire_out.begin() + static_cast<ptrdiff_t>(sizeof(IpcHeader)),
                wire_out.begin() + static_cast<ptrdiff_t>(bytes_read));
    return true;
}

bool ServiceIpcClient::ping(IpcPingResp& out, IpcStatus& status, uint32_t timeout_ms) const {
    std::vector<uint8_t> raw;
    if (!call(IpcCmd::Ping, nullptr, 0u, raw, status, timeout_ms) ||
        status != IpcStatus::Ok || raw.size() != sizeof(IpcPingResp)) {
        return false;
    }
    std::memcpy(&out, raw.data(), sizeof(IpcPingResp));
    return true;
}

bool ServiceIpcClient::get_status(IpcStatusResp& out, IpcStatus& status, uint32_t timeout_ms) const {
    std::vector<uint8_t> raw;
    if (!call(IpcCmd::GetStatus, nullptr, 0u, raw, status, timeout_ms) ||
        status != IpcStatus::Ok || raw.size() != sizeof(IpcStatusResp)) {
        return false;
    }
    std::memcpy(&out, raw.data(), sizeof(IpcStatusResp));
    return true;
}

bool ServiceIpcClient::list_devices(IpcDeviceListResp& out, IpcStatus& status, uint32_t timeout_ms) const {
    std::vector<uint8_t> raw;
    if (!call(IpcCmd::ListDevices, nullptr, 0u, raw, status, timeout_ms) ||
        status != IpcStatus::Ok || raw.size() != sizeof(IpcDeviceListResp)) {
        return false;
    }
    std::memcpy(&out, raw.data(), sizeof(IpcDeviceListResp));
    return true;
}

bool ServiceIpcClient::select_device(const std::string& device_key, IpcStatus& status, uint32_t timeout_ms) const {
    IpcDeviceKeyReq req{};
    copy_fixed_str(req.device_key, sizeof(req.device_key), device_key);
    std::vector<uint8_t> raw;
    return call(IpcCmd::SelectDevice, &req, sizeof(req), raw, status, timeout_ms) && status == IpcStatus::Ok;
}

bool ServiceIpcClient::set_profile(const std::string& device_key, uint8_t profile, IpcStatus& status, uint32_t timeout_ms) const {
    IpcSetProfileReq req{};
    copy_fixed_str(req.device_key, sizeof(req.device_key), device_key);
    req.profile = profile;
    std::vector<uint8_t> raw;
    return call(IpcCmd::SetProfile, &req, sizeof(req), raw, status, timeout_ms) && status == IpcStatus::Ok;
}

bool ServiceIpcClient::set_preferences(const IpcSetPreferencesReq& req, IpcStatus& status, uint32_t timeout_ms) const {
    std::vector<uint8_t> raw;
    return call(IpcCmd::SetPreferences, &req, sizeof(req), raw, status, timeout_ms) && status == IpcStatus::Ok;
}

bool ServiceIpcClient::set_ldac_quality(const std::string& device_key, uint8_t quality, IpcStatus& status, uint32_t timeout_ms) const {
    IpcSetQualityReq req{};
    copy_fixed_str(req.device_key, sizeof(req.device_key), device_key);
    req.quality = quality;
    std::vector<uint8_t> raw;
    return call(IpcCmd::SetLdacQuality, &req, sizeof(req), raw, status, timeout_ms) && status == IpcStatus::Ok;
}

bool ServiceIpcClient::reconnect(const std::string& device_key, IpcStatus& status, uint32_t timeout_ms) const {
    IpcDeviceKeyReq req{};
    copy_fixed_str(req.device_key, sizeof(req.device_key), device_key);
    std::vector<uint8_t> raw;
    return call(IpcCmd::Reconnect, &req, sizeof(req), raw, status, timeout_ms) && status == IpcStatus::Ok;
}

bool ServiceIpcClient::rollback_last_good(const std::string& device_key, IpcStatus& status, uint32_t timeout_ms) const {
    IpcDeviceKeyReq req{};
    copy_fixed_str(req.device_key, sizeof(req.device_key), device_key);
    std::vector<uint8_t> raw;
    return call(IpcCmd::RollbackLastGood, &req, sizeof(req), raw, status, timeout_ms) && status == IpcStatus::Ok;
}

bool ServiceIpcClient::poll_notification(IpcNotificationResp& out, IpcStatus& status, uint32_t timeout_ms) const {
    std::vector<uint8_t> raw;
    if (!call(IpcCmd::PollNotification, nullptr, 0u, raw, status, timeout_ms) ||
        status != IpcStatus::Ok || raw.size() != sizeof(IpcNotificationResp)) {
        return false;
    }
    std::memcpy(&out, raw.data(), sizeof(IpcNotificationResp));
    return true;
}

bool ServiceIpcClient::get_diagnostics(std::string& out_text, IpcStatus& status, uint32_t timeout_ms) const {
    std::vector<uint8_t> raw;
    if (!call(IpcCmd::GetDiagnostics, nullptr, 0u, raw, status, timeout_ms) || status != IpcStatus::Ok) {
        return false;
    }
    out_text.assign(reinterpret_cast<const char*>(raw.data()), raw.size());
    return true;
}

bool ServiceIpcClient::sim_control(IpcSimAction action, IpcStatus& status, uint32_t timeout_ms) const {
    IpcSimControlReq req{};
    req.action = static_cast<uint8_t>(action);
    std::vector<uint8_t> raw;
    return call(IpcCmd::SimControl, &req, sizeof(req), raw, status, timeout_ms) && status == IpcStatus::Ok;
}

} // namespace whbt

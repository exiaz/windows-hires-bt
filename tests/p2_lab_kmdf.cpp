// Manual integration probe for the isolated Win11-BT-Lab guest only.
// SCM passes "deny" without the service SID, or "allow", "disconnect",
// "remove-orderly", "remove-surprise" with it.
#define UNICODE
#define WIN32_LEAN_AND_MEAN
#include "l2cap_link.h"
#include "offline_driver.h"
extern "C" {
#include "sim_sink.h"
}
#include <cfgmgr32.h>
#include <sddl.h>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <deque>
#include <thread>
#include <utility>
#include <vector>

namespace {
wchar_t service[] = L"WindowsHiResBtSvc";
constexpr wchar_t sid[] = L"S-1-5-80-2223793949-1955342621-945377843-1208658334-837086116";
constexpr a2dp::Channel labSig{AVDTP_PSM, 0x40, 0x51, 672};
constexpr a2dp::Channel labMedia{AVDTP_PSM, 0x41, 0x52, 679};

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
// Setting bypassIocp prevents helper calls from queuing onto a shared IOCP.
struct Operation {
    HANDLE file;
    HANDLE event = nullptr;
    OVERLAPPED io{};
    whbt::Buffer bytes;
    whbt::Buffer out;
    DWORD result = ERROR_SUCCESS;
    DWORD returned = 0;

    Operation(HANDLE handle, DWORD code, whbt::Buffer input, size_t outputSize = 0,
              bool bypassIocp = false)
        : file(handle), bytes(std::move(input)), out(outputSize, 0) {
        event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!event) {
            result = GetLastError();
            return;
        }
        io.hEvent = bypassIocp
            ? reinterpret_cast<HANDLE>(reinterpret_cast<ULONG_PTR>(event) | 1)
            : event;
        result = DeviceIoControl(file, code, bytes.data(), static_cast<DWORD>(bytes.size()),
            outputSize ? out.data() : nullptr, static_cast<DWORD>(outputSize),
            &returned, &io) ? ERROR_SUCCESS : GetLastError();
    }
    Operation(HANDLE handle, DWORD code, UINT64 session, UINT64 token, size_t outputSize = 0,
              bool bypassIocp = false)
        : Operation(handle, code, whbt::request(session, 0, token),
                    code == WHBT_QUERY ? sizeof(WHBT_STATUS) : outputSize, bypassIocp) {}
    DWORD finish() {
        if (result == ERROR_IO_PENDING) {
            const DWORD wait = WaitForSingleObject(event, WHBT_LAB_TIMEOUT_MS + 5000);
            if (wait != WAIT_OBJECT_0) return ERROR_TIMEOUT;
            result = GetOverlappedResult(file, &io, &returned, FALSE) ? ERROR_SUCCESS : GetLastError();
        }
        return result;
    }
    ~Operation() {
        if (result == ERROR_IO_PENDING) {
            CancelIoEx(file, &io);
            if (WaitForSingleObject(event, 7000) != WAIT_OBJECT_0) ExitProcess(ERROR_TIMEOUT);
        }
        if (event) CloseHandle(event);
    }
};

// IOCP-tracked async request. Must complete via IOCP before destruction.
struct PendingTransfer {
    HANDLE file;
    OVERLAPPED io{};
    whbt::Buffer bytes;
    DWORD result = ERROR_SUCCESS;
    DWORD returned = 0;
    bool done = false;

    PendingTransfer(HANDLE handle, DWORD code, whbt::Buffer input)
        : file(handle), bytes(std::move(input)) {
        result = DeviceIoControl(file, code, bytes.data(), static_cast<DWORD>(bytes.size()),
            nullptr, 0, &returned, &io) ? ERROR_SUCCESS : GetLastError();
        if (result != ERROR_IO_PENDING) done = true;
    }
    DWORD wait(HANDLE port, DWORD timeoutMs = WHBT_LAB_TIMEOUT_MS + 5000) {
        if (done) return result;
        DWORD transferred = 0;
        ULONG_PTR key = 0;
        OVERLAPPED* completed = nullptr;
        const BOOL ok = GetQueuedCompletionStatus(port, &transferred, &key, &completed, timeoutMs);
        const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
        if (completed != &io || key != 1) ExitProcess(ERROR_TIMEOUT);
        returned = transferred;
        result = error;
        done = true;
        return result;
    }
    ~PendingTransfer() {
        if (!done) ExitProcess(ERROR_TIMEOUT);
    }
};

whbt::Buffer sampleRtp(size_t size, UINT8 tag = 0xaa) {
    whbt::Buffer data(size, 0);
    data[0] = 0x80;
    data[1] = 96;
    data[12] = 1;
    data[13] = tag;
    for (size_t i = 14; i < size; ++i) data[i] = static_cast<UINT8>((i * 31 + tag) & 0xff);
    return data;
}

size_t ldacFrameSize(const whbt::Buffer& packet) {
    if (packet.size() < 16 || packet[13] != 0xaa) return 0;
    const unsigned header = (packet[14] << 8) | packet[15];
    return ((header >> 2) & 511) + 4;
}

// Offline AVDTP/L2CAP signaling peer paired with live WhbtLab.sys media transfers.
struct L2capPeer {
    a2dp::L2capLink::Time now{};
    a2dp::L2capLink link;
    sim_sink sink{};
    std::deque<std::vector<uint8_t>> replies;

    explicit L2capPeer(bool abr = false, bool rejectLdac = false)
        : link(abr, [this] { return now; }) {
        sim_sink_init(&sink, [](void* ctx, const uint8_t* data, size_t size) {
            static_cast<L2capPeer*>(ctx)->replies.emplace_back(data, data + size);
            return 0;
        }, this);
        sink.reject_ldac = rejectLdac ? 1 : 0;
    }

    bool pump() {
        a2dp::Sdu p{};
        for (int i = 0; i < 64; ++i) {
            if (!replies.empty()) {
                const auto& data = replies.front();
                if (!link.receive(labSig.local, data.data(), data.size())) return false;
                replies.pop_front();
            } else if (link.take(p)) {
                if (p.token || p.destination != labSig.remote || p.bytes.size() > labSig.tx_mtu)
                    return false;
                sim_sink_on_signal(&sink, p.bytes.data(), p.bytes.size());
            } else {
                return true;
            }
        }
        return false;
    }

    bool startStream() {
        if (!link.connect(labSig, true) || !pump()) return false;
        if (!link.media_request() || link.session().state() != AVDTP_SRC_WAIT_MEDIA) return false;
        if (!link.attach_media(link.media_request(), labMedia, true) || !pump()) return false;
        return sink.streaming != 0 && link.session().state() == AVDTP_SRC_STREAMING;
    }
};

// Return the failing source line to SCM without writing logs or device data.
#define REQUIRE(test) do { if (!(test)) return __LINE__; } while (0)

DWORD asyncWaitProbe(PCWSTR path) {
    File file(path, GENERIC_READ | GENERIC_WRITE, FILE_FLAG_OVERLAPPED);
    REQUIRE(file.valid());
    Operation queryOp(file.handle, WHBT_QUERY, 0, 0);
    WHBT_STATUS status{};
    REQUIRE(queryOp.finish() == ERROR_SUCCESS);
    REQUIRE(whbt::decode_status(queryOp.out, queryOp.returned, status));
    const auto session = status.session;
    auto command = [&](DWORD code, UINT64 token) {
        return Operation(file.handle, code, session, token).finish();
    };
    Operation first(file.handle, WHBT_LAB_WAIT, session, 1);
    REQUIRE(first.result == ERROR_IO_PENDING);
    REQUIRE(command(WHBT_LAB_WAIT, 2) == ERROR_BUSY);
    REQUIRE(WaitForSingleObject(first.event, 0) == WAIT_TIMEOUT);
    REQUIRE(command(WHBT_LAB_COMPLETE, 2) == ERROR_NOT_FOUND);
    // Reject non-zero output while a 0-byte wait is pending without dropping the wait.
    REQUIRE(Operation(file.handle, WHBT_LAB_COMPLETE, session, 1, 64).finish() == ERROR_INVALID_USER_BUFFER);
    REQUIRE(WaitForSingleObject(first.event, 0) == WAIT_TIMEOUT);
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
    PendingTransfer closing(file.handle, WHBT_LAB_WAIT, whbt::request(session, 0, 52));
    REQUIRE(closing.result == ERROR_IO_PENDING);
    REQUIRE(CloseHandle(file.handle));
    file.handle = INVALID_HANDLE_VALUE;
    const DWORD outcome = closing.wait(port, 7000);
    CloseHandle(port);
    REQUIRE(outcome == ERROR_OPERATION_ABORTED && !closing.returned);
    return 0;
}

DWORD l2capStreamOverKernel(HANDLE file, HANDLE port, UINT64 session, UINT64& nextToken,
                            bool fallback) {
    L2capPeer peer(false, fallback);
    REQUIRE(peer.startStream());
    const int16_t pcm[4800 * 2]{};
    REQUIRE(peer.link.write(pcm, 4800, 48000));
    REQUIRE(peer.link.close());

    size_t count = 0;
    while (peer.link.session().state() == AVDTP_SRC_STREAMING && count < 64) {
        a2dp::Sdu tx{};
        REQUIRE(peer.link.take(tx) && tx.token && tx.destination == labMedia.remote);
        REQUIRE(tx.bytes.size() > 13 && tx.bytes.size() <= labMedia.tx_mtu);
        REQUIRE(tx.bytes[13] == (fallback ? 0x9c : 0xaa));

        const UINT64 kernelToken = ++nextToken;
        PendingTransfer transfer(file, WHBT_LAB_TRANSFER,
                                 whbt::request(session, 0, kernelToken, tx.bytes));
        REQUIRE(transfer.result == ERROR_IO_PENDING);
        // Active completion has not been acknowledged to L2capLink yet.
        REQUIRE(peer.link.session().tx_stats().completed == count);

        Operation complete(file, WHBT_LAB_COMPLETE, session, kernelToken, WHBT_MAX_MEDIA, true);
        REQUIRE(complete.finish() == ERROR_SUCCESS);
        REQUIRE(complete.returned == tx.bytes.size());
        REQUIRE(std::memcmp(complete.out.data(), tx.bytes.data(), tx.bytes.size()) == 0);

        REQUIRE(transfer.wait(port) == ERROR_SUCCESS && !transfer.returned);
        REQUIRE(peer.link.complete(tx.token, true));
        ++count;
    }
    REQUIRE(count >= 5 && peer.link.session().tx_stats().completed == count);
    REQUIRE(!peer.link.session().tx_stats().failed && !peer.link.session().tx_stats().dropped);
    REQUIRE(peer.link.session().active_codec() == A2DP_SEL_NONE ||
            peer.link.session().state() == AVDTP_SRC_CLOSING);
    REQUIRE(peer.pump());
    REQUIRE(peer.link.session().state() == AVDTP_SRC_IDLE && !peer.sink.streaming);
    return 0;
}

DWORD l2capAbrOverKernel(HANDLE file, HANDLE port, UINT64 session, UINT64& nextToken) {
    L2capPeer peer(true, false);
    REQUIRE(peer.startStream());
    const int16_t pcm[960 * 2]{};
    size_t peakQueue = 0;
    size_t normalSize = 0;
    size_t congestedSize = 0;
    UINT64 inFlightKernel = 0;
    UINT64 inFlightLink = 0;
    whbt::Buffer inFlightBytes;
    std::unique_ptr<PendingTransfer> active;

    auto submitIfReady = [&]() -> DWORD {
        if (active || peer.link.session().state() != AVDTP_SRC_STREAMING) return 0;
        a2dp::Sdu tx{};
        if (!peer.link.take(tx)) return 0;
        REQUIRE(tx.token && tx.destination == labMedia.remote);
        inFlightKernel = ++nextToken;
        inFlightLink = tx.token;
        inFlightBytes = std::move(tx.bytes);
        active = std::make_unique<PendingTransfer>(
            file, WHBT_LAB_TRANSFER, whbt::request(session, 0, inFlightKernel, inFlightBytes));
        REQUIRE(active->result == ERROR_IO_PENDING);
        return 0;
    };

    auto completeOne = [&]() -> DWORD {
        REQUIRE(active != nullptr);
        Operation complete(file, WHBT_LAB_COMPLETE, session, inFlightKernel, WHBT_MAX_MEDIA, true);
        REQUIRE(complete.finish() == ERROR_SUCCESS);
        REQUIRE(complete.returned == inFlightBytes.size());
        REQUIRE(std::memcmp(complete.out.data(), inFlightBytes.data(), inFlightBytes.size()) == 0);
        REQUIRE(active->wait(port) == ERROR_SUCCESS && !active->returned);
        active.reset();
        REQUIRE(peer.link.complete(inFlightLink, true));
        return submitIfReady();
    };

    for (int tick = 0; tick < 120; ++tick) {
        REQUIRE(peer.link.write(pcm, 960, 48000));
        if (const DWORD err = submitIfReady()) return err;
        // Stall completions for 100 ms (5 ticks) to build TX queue depth.
        if (tick < 10 || tick >= 15) {
            while (active && peer.link.session().queue_depth()) {
                if (const DWORD err = completeOne()) return err;
            }
        }
        if (peer.link.session().queue_depth() > peakQueue)
            peakQueue = peer.link.session().queue_depth();
        peer.now += a2dp::L2capLink::interval;
        peer.link.dispatch();
        if (tick == 9) normalSize = ldacFrameSize(inFlightBytes);
        if (tick >= 15 && !congestedSize) {
            const size_t current = ldacFrameSize(inFlightBytes);
            if (current > 0 && current < normalSize) congestedSize = current;
        }
        if (congestedSize) break;
    }
    REQUIRE(peakQueue > 1 && peakQueue < a2dp::Session::kMaxPending);
    REQUIRE(normalSize == 220 && congestedSize > 0 && congestedSize < normalSize);
    REQUIRE(peer.link.session().active_codec() == A2DP_SEL_LDAC);
    REQUIRE(peer.link.close());
    while (active) {
        if (const DWORD err = completeOne()) return err;
    }
    REQUIRE(peer.pump());
    REQUIRE(peer.link.session().state() == AVDTP_SRC_IDLE);
    REQUIRE(!peer.link.session().tx_stats().failed && !peer.link.session().tx_stats().dropped);
    return 0;
}

DWORD asyncTransferProbe(PCWSTR path) {
    File file(path, GENERIC_READ | GENERIC_WRITE, FILE_FLAG_OVERLAPPED);
    REQUIRE(file.valid());
    HANDLE port = CreateIoCompletionPort(file.handle, nullptr, 1, 1);
    REQUIRE(port);
    struct PortGuard {
        HANDLE handle;
        ~PortGuard() { if (handle) CloseHandle(handle); }
    } guard{port};

    Operation queryOp(file.handle, WHBT_QUERY, 0, 0, 0, true);
    WHBT_STATUS status{};
    REQUIRE(queryOp.finish() == ERROR_SUCCESS);
    REQUIRE(whbt::decode_status(queryOp.out, queryOp.returned, status));
    const auto session = status.session;
    UINT64 nextToken = 0;

    // Buffer validation and size enforcement on WHBT_LAB_TRANSFER / WHBT_LAB_COMPLETE.
    const auto validPayload = sampleRtp(679, 0xaa);
    auto badRtp = validPayload;
    badRtp[0] ^= 0xff;
    REQUIRE(Operation(file.handle, WHBT_LAB_TRANSFER,
                      whbt::request(session, 0, 1), 0, true).finish() == ERROR_INVALID_USER_BUFFER);
    REQUIRE(Operation(file.handle, WHBT_LAB_TRANSFER,
                      whbt::request(session, 0, 1, badRtp), 0, true).finish() == ERROR_INVALID_PARAMETER);
    REQUIRE(Operation(file.handle, WHBT_LAB_TRANSFER,
                      whbt::request(session, 0x41, 1, validPayload), 0, true).finish() == ERROR_INVALID_PARAMETER);
    REQUIRE(Operation(file.handle, WHBT_LAB_TRANSFER,
                      whbt::request(session - 1, 0, 1, validPayload), 0, true).finish() == ERROR_INVALID_HANDLE);
    REQUIRE(Operation(file.handle, WHBT_LAB_TRANSFER,
                      whbt::request(session, 0, 1, validPayload), 64, true).finish() == ERROR_INVALID_USER_BUFFER);

    // Submit a real buffered transfer, verify kernel preserves exact payload bytes.
    const UINT64 t1 = ++nextToken;
    PendingTransfer first(file.handle, WHBT_LAB_TRANSFER,
                          whbt::request(session, 0, t1, validPayload));
    REQUIRE(first.result == ERROR_IO_PENDING);
    // Overwrite user-mode copy after submission; METHOD_BUFFERED already captured kernel copy.
    std::fill(first.bytes.begin(), first.bytes.end(), UINT8(0x5a));
    REQUIRE(Operation(file.handle, WHBT_LAB_TRANSFER,
                      whbt::request(session, 0, t1 + 1, validPayload), 0, true).finish() == ERROR_BUSY);
    REQUIRE(Operation(file.handle, WHBT_LAB_WAIT, session, t1 + 1, 0, true).finish() == ERROR_BUSY);
    // Too-small complete output must be rejected without dropping the pending transfer.
    REQUIRE(Operation(file.handle, WHBT_LAB_COMPLETE, session, t1, 0, true).finish() == ERROR_INVALID_USER_BUFFER);
    REQUIRE(Operation(file.handle, WHBT_LAB_COMPLETE, session, t1, validPayload.size() - 1, true).finish() == ERROR_INVALID_USER_BUFFER);
    REQUIRE(Operation(file.handle, WHBT_LAB_COMPLETE, session, t1 + 1, WHBT_MAX_MEDIA, true).finish() == ERROR_NOT_FOUND);
    Operation firstDone(file.handle, WHBT_LAB_COMPLETE, session, t1, WHBT_MAX_MEDIA, true);
    REQUIRE(firstDone.finish() == ERROR_SUCCESS);
    REQUIRE(firstDone.returned == validPayload.size());
    REQUIRE(std::memcmp(firstDone.out.data(), validPayload.data(), validPayload.size()) == 0);
    REQUIRE(first.wait(port) == ERROR_SUCCESS && !first.returned);
    REQUIRE(Operation(file.handle, WHBT_LAB_TRANSFER,
                      whbt::request(session, 0, t1, validPayload), 0, true).finish() == ERROR_NOT_FOUND);

    // CancelIoEx vs WHBT_LAB_COMPLETE race with real variable-sized RTP buffers.
    for (int i = 0; i < 16; ++i) {
        const UINT64 token = ++nextToken;
        const auto payload = sampleRtp(233 + static_cast<size_t>(i * 19), static_cast<UINT8>(0x10 + i));
        PendingTransfer transfer(file.handle, WHBT_LAB_TRANSFER,
                                 whbt::request(session, 0, token, payload));
        REQUIRE(transfer.result == ERROR_IO_PENDING);
        DWORD cancel = ERROR_SUCCESS;
        std::thread contender([&] {
            if (!CancelIoEx(file.handle, &transfer.io)) cancel = GetLastError();
        });
        if (i & 1) SwitchToThread();
        Operation complete(file.handle, WHBT_LAB_COMPLETE, session, token, WHBT_MAX_MEDIA, true);
        const DWORD release = complete.finish();
        contender.join();
        REQUIRE(cancel == ERROR_SUCCESS || cancel == ERROR_NOT_FOUND);
        const DWORD outcome = transfer.wait(port);
        if (release == ERROR_SUCCESS) {
            REQUIRE(outcome == ERROR_SUCCESS && !transfer.returned);
            REQUIRE(complete.returned == payload.size());
            REQUIRE(std::memcmp(complete.out.data(), payload.data(), payload.size()) == 0);
        } else {
            REQUIRE(release == ERROR_NOT_FOUND && !complete.returned);
            REQUIRE(outcome == ERROR_OPERATION_ABORTED && !transfer.returned);
        }
        REQUIRE(Operation(file.handle, WHBT_LAB_COMPLETE, session, token, WHBT_MAX_MEDIA, true).finish() == ERROR_NOT_FOUND);
    }

    // L2CAP + LDAC 48 kHz, SBC fallback, and LDAC ABR over live WhbtLab.sys transfers.
    if (const DWORD err = l2capStreamOverKernel(file.handle, port, session, nextToken, false)) return err;
    if (const DWORD err = l2capStreamOverKernel(file.handle, port, session, nextToken, true)) return err;
    if (const DWORD err = l2capAbrOverKernel(file.handle, port, session, nextToken)) return err;

    // L2CAP 250 ms media timeout -> WHBT_LAB_CANCEL -> IOCP abort -> AVDTP Abort.
    {
        L2capPeer peer(false, false);
        REQUIRE(peer.startStream());
        const int16_t pcm[960 * 2]{};
        REQUIRE(peer.link.write(pcm, 960, 48000));
        a2dp::Sdu tx{};
        REQUIRE(peer.link.take(tx) && tx.token);
        const UINT64 token = ++nextToken;
        PendingTransfer transfer(file.handle, WHBT_LAB_TRANSFER,
                                 whbt::request(session, 0, token, tx.bytes));
        REQUIRE(transfer.result == ERROR_IO_PENDING);
        peer.now += a2dp::L2capLink::media_timeout;
        peer.link.dispatch();
        REQUIRE(peer.link.session().state() == AVDTP_SRC_ABORTING);
        REQUIRE(Operation(file.handle, WHBT_LAB_CANCEL, session, token, 0, true).finish() == ERROR_SUCCESS);
        REQUIRE(transfer.wait(port) == ERROR_OPERATION_ABORTED && !transfer.returned);
        REQUIRE(!peer.link.complete(tx.token, false));
        REQUIRE(peer.link.session().tx_stats().cancelled == 1 && !peer.link.session().queue_depth());
        REQUIRE(peer.pump() && peer.link.session().state() == AVDTP_SRC_IDLE);
    }

    // Kernel 2 s timeout on an uncompleted LDAC RTP transfer -> L2CAP failure & Abort.
    {
        L2capPeer peer(false, false);
        REQUIRE(peer.startStream());
        const int16_t pcm[960 * 2]{};
        REQUIRE(peer.link.write(pcm, 960, 48000));
        a2dp::Sdu tx{};
        REQUIRE(peer.link.take(tx) && tx.token);
        const UINT64 token = ++nextToken;
        const auto start = GetTickCount64();
        PendingTransfer transfer(file.handle, WHBT_LAB_TRANSFER,
                                 whbt::request(session, 0, token, tx.bytes));
        REQUIRE(transfer.result == ERROR_IO_PENDING);
        REQUIRE(transfer.wait(port) == ERROR_SEM_TIMEOUT && !transfer.returned);
        REQUIRE(GetTickCount64() - start + 50 >= WHBT_LAB_TIMEOUT_MS);
        REQUIRE(Operation(file.handle, WHBT_LAB_COMPLETE, session, token, WHBT_MAX_MEDIA, true).finish() == ERROR_NOT_FOUND);
        REQUIRE(!peer.link.complete(tx.token, false));
        REQUIRE(peer.link.session().tx_stats().failed == 1 && peer.link.session().state() == AVDTP_SRC_ABORTING);
        REQUIRE(peer.pump() && peer.link.session().state() == AVDTP_SRC_IDLE);
    }

    // Handle close with a real buffered transfer still pending -> IOCP receives abort.
    const UINT64 closingToken = ++nextToken;
    PendingTransfer closing(file.handle, WHBT_LAB_TRANSFER,
                            whbt::request(session, 0, closingToken, sampleRtp(233, 0xaa)));
    REQUIRE(closing.result == ERROR_IO_PENDING);
    REQUIRE(CloseHandle(file.handle));
    file.handle = INVALID_HANDLE_VALUE;
    REQUIRE(closing.wait(port, 7000) == ERROR_OPERATION_ABORTED && !closing.returned);
    return 0;
}

DWORD disconnectProbe(PCWSTR path, SERVICE_STATUS_HANDLE svc) {
    File file(path, GENERIC_READ | GENERIC_WRITE, FILE_FLAG_OVERLAPPED);
    REQUIRE(file.valid());
    Operation queryOp(file.handle, WHBT_QUERY, 0, 0);
    WHBT_STATUS status{};
    REQUIRE(queryOp.finish() == ERROR_SUCCESS);
    REQUIRE(whbt::decode_status(queryOp.out, queryOp.returned, status));

    L2capPeer peer(false, false);
    REQUIRE(peer.startStream());
    const int16_t pcm[960 * 2]{};
    REQUIRE(peer.link.write(pcm, 960, 48000));
    a2dp::Sdu tx{};
    REQUIRE(peer.link.take(tx) && tx.token);

    Operation pending(file.handle, WHBT_LAB_TRANSFER,
                      whbt::request(status.session, 0, 1, tx.bytes));
    REQUIRE(pending.result == ERROR_IO_PENDING);
    REQUIRE(WaitForSingleObject(pending.event, 0) == WAIT_TIMEOUT);

    // End this test service with a live file and buffered transfer pending in kernel.
    SERVICE_STATUS stopped{};
    stopped.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    stopped.dwCurrentState = SERVICE_STOPPED;
    REQUIRE(SetServiceStatus(svc, &stopped));
    ExitProcess(0);
}

struct QueryRemoveContext {
    HANDLE queryRemove = nullptr;
    HANDLE closed = nullptr;
};

DWORD CALLBACK onDeviceNotify(HCMNOTIFICATION, PVOID context, CM_NOTIFY_ACTION action,
                              PCM_NOTIFY_EVENT_DATA, DWORD) {
    auto* ctx = static_cast<QueryRemoveContext*>(context);
    if (action == CM_NOTIFY_ACTION_DEVICEQUERYREMOVE) {
        SetEvent(ctx->queryRemove);
        WaitForSingleObject(ctx->closed, 7000);
        return ERROR_SUCCESS;
    }
    return ERROR_SUCCESS;
}

DWORD removalProbe(PCWSTR path, SERVICE_STATUS_HANDLE svc, bool surprise) {
    File file(path, GENERIC_READ | GENERIC_WRITE, FILE_FLAG_OVERLAPPED);
    REQUIRE(file.valid());
    HANDLE port = CreateIoCompletionPort(file.handle, nullptr, 1, 1);
    REQUIRE(port);
    struct HandleGuard {
        HANDLE handle;
        ~HandleGuard() { if (handle) CloseHandle(handle); }
    } portGuard{port};

    QueryRemoveContext notifyCtx{};
    HCMNOTIFICATION notify = nullptr;
    if (!surprise) {
        notifyCtx.queryRemove = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        notifyCtx.closed = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        REQUIRE(notifyCtx.queryRemove && notifyCtx.closed);
        CM_NOTIFY_FILTER filter{};
        filter.cbSize = sizeof(filter);
        filter.FilterType = CM_NOTIFY_FILTER_TYPE_DEVICEHANDLE;
        filter.u.DeviceHandle.hTarget = file.handle;
        REQUIRE(CM_Register_Notification(&filter, &notifyCtx, onDeviceNotify, &notify) == CR_SUCCESS);
    }
    struct NotifyGuard {
        HCMNOTIFICATION& h;
        QueryRemoveContext& ctx;
        ~NotifyGuard() {
            if (ctx.closed) SetEvent(ctx.closed);
            if (h) CM_Unregister_Notification(h);
            if (ctx.queryRemove) CloseHandle(ctx.queryRemove);
            if (ctx.closed) CloseHandle(ctx.closed);
        }
    } notifyGuard{notify, notifyCtx};

    Operation queryOp(file.handle, WHBT_QUERY, 0, 0, 0, true);
    WHBT_STATUS status{};
    REQUIRE(queryOp.finish() == ERROR_SUCCESS);
    REQUIRE(whbt::decode_status(queryOp.out, queryOp.returned, status));
    const UINT64 session = status.session;

    L2capPeer peer(false, false);
    REQUIRE(peer.startStream());
    const int16_t pcm[960 * 2]{};
    REQUIRE(peer.link.write(pcm, 960, 48000));
    a2dp::Sdu tx{};
    REQUIRE(peer.link.take(tx) && tx.token);

    PendingTransfer transfer(file.handle, WHBT_LAB_TRANSFER,
                             whbt::request(session, 0, 1, tx.bytes));
    REQUIRE(transfer.result == ERROR_IO_PENDING);
    DWORD bytes = 0;
    ULONG_PTR key = 0;
    OVERLAPPED* completed = nullptr;
    REQUIRE(!GetQueuedCompletionStatus(port, &bytes, &key, &completed, 0) &&
            GetLastError() == WAIT_TIMEOUT && !completed);

    // Signal SERVICE_RUNNING only once the kernel transfer is confirmed pending.
    SERVICE_STATUS running{};
    running.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    running.dwCurrentState = SERVICE_RUNNING;
    REQUIRE(SetServiceStatus(svc, &running));

    if (!surprise) {
        REQUIRE(WaitForSingleObject(notifyCtx.queryRemove, 10000) == WAIT_OBJECT_0);
        // Transfer must still be pending in kernel when PnP query-remove arrives.
        REQUIRE(!GetQueuedCompletionStatus(port, &bytes, &key, &completed, 0) &&
                GetLastError() == WAIT_TIMEOUT && !completed);
        // Close handle without CancelIoEx so kernel LabCleanup cancels the pending transfer.
        REQUIRE(CloseHandle(file.handle));
        file.handle = INVALID_HANDLE_VALUE;
        const DWORD outcome = transfer.wait(port, 7000);
        peer.link.disconnect();
        SetEvent(notifyCtx.closed);
        REQUIRE(outcome == ERROR_OPERATION_ABORTED && !transfer.returned);
        REQUIRE(peer.link.session().state() == AVDTP_SRC_IDLE);
        return 0;
    }

    // Surprise removal: keep handle OPEN until kernel EvtDeviceSurpriseRemoval completes it.
    const DWORD outcome = transfer.wait(port, 7000);
    REQUIRE(outcome == ERROR_DEVICE_REMOVED && !transfer.returned);

    // While the zombie handle is still open, further IOCTLs must fail cleanly.
    const DWORD qErr = Operation(file.handle, WHBT_QUERY, 0, 0, 0, true).finish();
    REQUIRE(qErr != ERROR_SUCCESS && qErr != ERROR_IO_PENDING);
    const DWORD tErr = Operation(file.handle, WHBT_LAB_TRANSFER,
                                 whbt::request(session, 0, 2, tx.bytes), 0, true).finish();
    REQUIRE(tErr != ERROR_SUCCESS && tErr != ERROR_IO_PENDING);
    const DWORD cErr = Operation(file.handle, WHBT_LAB_COMPLETE, session, 1,
                                 WHBT_MAX_MEDIA, true).finish();
    REQUIRE(cErr != ERROR_SUCCESS && cErr != ERROR_IO_PENDING);

    peer.link.disconnect();
    REQUIRE(peer.link.session().state() == AVDTP_SRC_IDLE);
    REQUIRE(CloseHandle(file.handle));
    file.handle = INVALID_HANDLE_VALUE;
    return 0;
}

DWORD findLabInterface(wchar_t (&path)[1024]) {
    GUID interfaceId = WHBT_LAB_INTERFACE;
    REQUIRE(CM_Get_Device_Interface_ListW(&interfaceId, nullptr,
        path, ARRAYSIZE(path), CM_GET_DEVICE_INTERFACE_LIST_PRESENT) == CR_SUCCESS);
    REQUIRE(*path && !path[wcslen(path) + 1]);
    return 0;
}

DWORD probe(bool allow) {
    REQUIRE(membership(sid, allow));
    wchar_t path[1024]{};
    if (const DWORD err = findLabInterface(path)) return err;
    constexpr DWORD rw = GENERIC_READ | GENERIC_WRITE;
    if (!allow) {
        for (DWORD access : {DWORD(GENERIC_READ), DWORD(GENERIC_WRITE), rw}) {
            File denied(path, access);
            REQUIRE(!denied.valid() && GetLastError() == ERROR_ACCESS_DENIED);
        }
        return 0;
    }

    if (const auto error = asyncWaitProbe(path)) return error;
    if (const auto error = asyncTransferProbe(path)) return error;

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
        REQUIRE(rejected(file.handle, WHBT_SEND_MEDIA,
                         whbt::request(first, 0x41, 1, sampleRtp(233, 0xaa)),
                         0, ERROR_NOT_READY));
        REQUIRE(rejected(file.handle, WHBT_OPEN_SIGNAL, whbt::request(first), 0, ERROR_NOT_READY));
        REQUIRE(rejected(file.handle, WHBT_CLOSE_SIGNAL, whbt::request(first), 0, ERROR_NOT_READY));
        REQUIRE(rejected(file.handle, WHBT_OPEN_MEDIA, whbt::request(first), 0, ERROR_NOT_READY));
        REQUIRE(rejected(file.handle, WHBT_CLOSE_MEDIA, whbt::request(first, 0x41), 0, ERROR_NOT_READY));
        REQUIRE(rejected(file.handle, WHBT_WAIT_EVENT, whbt::request(first),
                         sizeof(WHBT_STATUS), ERROR_NOT_READY));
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
    REQUIRE(rejected(read.handle, WHBT_OPEN_SIGNAL, whbt::request(second),
                     0, ERROR_ACCESS_DENIED));
    REQUIRE(rejected(read.handle, WHBT_LAB_TRANSFER,
                     whbt::request(second, 0, 1, sampleRtp(233, 0xaa)),
                     0, ERROR_ACCESS_DENIED));
    return 0;
}

void WINAPI control(DWORD) {}

void WINAPI run(DWORD count, LPWSTR* args) {
    const auto handle = RegisterServiceCtrlHandlerW(service, control);
    if (!handle) return;
    const bool deferredRunning = count == 2 &&
        (!wcscmp(args[1], L"remove-orderly") || !wcscmp(args[1], L"remove-surprise"));
    SERVICE_STATUS status{};
    status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    status.dwCurrentState = deferredRunning ? SERVICE_START_PENDING : SERVICE_RUNNING;
    if (deferredRunning) {
        status.dwCheckPoint = 1;
        status.dwWaitHint = 10000;
    }
    if (!SetServiceStatus(handle, &status)) return;

    DWORD result = ERROR_INVALID_PARAMETER;
    if (count == 2 && membership(L"S-1-5-19", true)) {
        if (!wcscmp(args[1], L"deny") || !wcscmp(args[1], L"allow")) {
            result = probe(!wcscmp(args[1], L"allow"));
        } else if (membership(sid, true)) {
            wchar_t path[1024]{};
            result = findLabInterface(path);
            if (!result) {
                if (!wcscmp(args[1], L"disconnect")) result = disconnectProbe(path, handle);
                else if (!wcscmp(args[1], L"remove-orderly")) result = removalProbe(path, handle, false);
                else if (!wcscmp(args[1], L"remove-surprise")) result = removalProbe(path, handle, true);
                else result = ERROR_INVALID_PARAMETER;
            }
        } else {
            result = ERROR_ACCESS_DENIED;
        }
    }
    status.dwCurrentState = SERVICE_STOPPED;
    status.dwCheckPoint = 0;
    status.dwWaitHint = 0;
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

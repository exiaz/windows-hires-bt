#include "service_engine.h"

#include <algorithm>
#include <cstring>

namespace whbt {

// ---- PcmRingBuffer --------------------------------------------------------

PcmRingBuffer::PcmRingBuffer(size_t capacity_frames) {
    set_capacity(capacity_frames);
}

void PcmRingBuffer::set_capacity(size_t capacity_frames) {
    const size_t cap = std::max<size_t>(capacity_frames, 256);
    if (cap == capacity_) return;
    std::vector<int16_t> next(cap * 2, 0);
    const size_t keep = std::min(count_, cap);
    if (count_ > cap) overrun_frames_ += (count_ - cap);
    for (size_t i = 0; i < keep; ++i) {
        const size_t src = ((head_ + i) % capacity_) * 2;
        next[i * 2] = storage_[src];
        next[i * 2 + 1] = storage_[src + 1];
    }
    storage_ = std::move(next);
    capacity_ = cap;
    head_ = 0;
    count_ = keep;
}

size_t PcmRingBuffer::push(const int16_t* stereo_pcm, size_t frames) {
    if (!stereo_pcm || !frames || !capacity_) return 0;
    const size_t free_frames = capacity_ - count_;
    const size_t accept = std::min(frames, free_frames);
    if (frames > accept) overrun_frames_ += (frames - accept);
    for (size_t i = 0; i < accept; ++i) {
        const size_t dst = ((head_ + count_ + i) % capacity_) * 2;
        storage_[dst] = stereo_pcm[i * 2];
        storage_[dst + 1] = stereo_pcm[i * 2 + 1];
    }
    count_ += accept;
    return accept;
}

size_t PcmRingBuffer::pop(int16_t* stereo_out, size_t frames) {
    if (!stereo_out || !frames) return 0;
    if (count_ < frames) ++underrun_events_;
    const size_t take = std::min(frames, count_);
    for (size_t i = 0; i < take; ++i) {
        const size_t src = ((head_ + i) % capacity_) * 2;
        stereo_out[i * 2] = storage_[src];
        stereo_out[i * 2 + 1] = storage_[src + 1];
    }
    head_ = (head_ + take) % capacity_;
    count_ -= take;
    return take;
}

void PcmRingBuffer::clear() {
    head_ = 0;
    count_ = 0;
}

// ---- OfflineServiceDriver -------------------------------------------------

OfflineServiceDriver::OfflineServiceDriver(OfflineDriver& driver, UINT64 owner_file)
    : driver_(driver), owner_(owner_file) {}

void OfflineServiceDriver::simulate_removal() {
    removed_ = true;
    driver_.shutdown();
}

WHBT_RESULT OfflineServiceDriver::query(WHBT_STATUS& status) {
    if (removed_) return WhbtNotReady;
    auto buf = request();
    const auto reply = driver_.ioctl(owner_, FILE_READ_ACCESS, WHBT_QUERY,
                                     buf, buf.size(), sizeof(WHBT_STATUS));
    if (reply.result != WhbtOk) return reply.result;
    return decode_status(buf, reply.bytes, status) ? WhbtOk : WhbtFailed;
}

WHBT_RESULT OfflineServiceDriver::poll_event(UINT64 session, WHBT_STATUS& status) {
    if (removed_) return WhbtNotReady;
    auto buf = request(session);
    const auto reply = driver_.ioctl(owner_, FILE_READ_ACCESS, WHBT_WAIT_EVENT,
                                     buf, buf.size(), sizeof(WHBT_STATUS));
    if (reply.result != WhbtOk) return reply.result;
    return decode_status(buf, reply.bytes, status) ? WhbtOk : WhbtFailed;
}

WHBT_RESULT OfflineServiceDriver::open_signal(UINT64 session) {
    if (removed_) return WhbtNotReady;
    auto buf = request(session);
    return driver_.ioctl(owner_, FILE_WRITE_ACCESS, WHBT_OPEN_SIGNAL, buf, buf.size(), 0).result;
}

WHBT_RESULT OfflineServiceDriver::close_signal(UINT64 session) {
    if (removed_) return WhbtNotReady;
    auto buf = request(session);
    return driver_.ioctl(owner_, FILE_WRITE_ACCESS, WHBT_CLOSE_SIGNAL, buf, buf.size(), 0).result;
}

WHBT_RESULT OfflineServiceDriver::open_media(UINT64 session) {
    if (removed_) return WhbtNotReady;
    auto buf = request(session);
    return driver_.ioctl(owner_, FILE_WRITE_ACCESS, WHBT_OPEN_MEDIA, buf, buf.size(), 0).result;
}

WHBT_RESULT OfflineServiceDriver::close_media(UINT64 session, UINT16 media_cid) {
    if (removed_) return WhbtNotReady;
    auto buf = request(session, media_cid);
    return driver_.ioctl(owner_, FILE_WRITE_ACCESS, WHBT_CLOSE_MEDIA, buf, buf.size(), 0).result;
}

WHBT_RESULT OfflineServiceDriver::read_signal(UINT64 session, UINT16 signal_cid, Buffer& sdu) {
    if (removed_) return WhbtNotReady;
    auto buf = request(session, signal_cid);
    buf.resize(WHBT_MAX_SIGNAL);
    const auto reply = driver_.ioctl(owner_, FILE_READ_ACCESS, WHBT_READ_SIGNAL,
                                     buf, sizeof(WHBT_REQUEST), buf.size());
    if (reply.result != WhbtOk) return reply.result;
    sdu.assign(buf.begin(), buf.begin() + static_cast<ptrdiff_t>(reply.bytes));
    return WhbtOk;
}

WHBT_RESULT OfflineServiceDriver::send_signal(UINT64 session, UINT16 signal_cid, const Buffer& sdu) {
    if (removed_) return WhbtNotReady;
    auto buf = request(session, signal_cid, 0, sdu);
    if (buf.empty()) return WhbtBadSize;
    return driver_.ioctl(owner_, FILE_WRITE_ACCESS, WHBT_SEND_SIGNAL, buf, buf.size(), 0).result;
}

WHBT_RESULT OfflineServiceDriver::submit_media(UINT64 session, UINT16 media_cid,
                                               UINT64 token, const Buffer& rtp) {
    if (removed_) return WhbtNotReady;
    auto buf = request(session, media_cid, token, rtp);
    if (buf.empty()) return WhbtBadSize;
    return driver_.ioctl(owner_, FILE_WRITE_ACCESS, WHBT_SEND_MEDIA, buf, buf.size(), 0).result;
}

WHBT_RESULT OfflineServiceDriver::cancel_media(UINT64 session, UINT16 media_cid, UINT64 token) {
    if (removed_) return WhbtNotReady;
    auto buf = request(session, media_cid, token);
    return driver_.ioctl(owner_, FILE_WRITE_ACCESS, WHBT_CANCEL, buf, buf.size(), 0).result;
}

WHBT_RESULT OfflineServiceDriver::poll_media(UINT64& token) {
    const auto res = driver_.poll(token);
    if (removed_ && res == WhbtEmpty) return WhbtNotReady;
    return res;
}

// ---- WinDeviceDriver ------------------------------------------------------

WinDeviceDriver::~WinDeviceDriver() {
    close();
}

DWORD CALLBACK WinDeviceDriver::on_notify(HCMNOTIFICATION, PVOID ctx, CM_NOTIFY_ACTION action,
                                          PCM_NOTIFY_EVENT_DATA, DWORD) {
    auto* self = static_cast<WinDeviceDriver*>(ctx);
    if (action == CM_NOTIFY_ACTION_DEVICEQUERYREMOVE && self && self->query_remove_event_) {
        SetEvent(self->query_remove_event_);
    }
    return ERROR_SUCCESS;
}

bool WinDeviceDriver::open(const std::wstring& device_interface_path) {
    close();
    removed_ = false;
    file_ = CreateFileW(device_interface_path.c_str(), GENERIC_READ | GENERIC_WRITE,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                        FILE_FLAG_OVERLAPPED, nullptr);
    if (file_ == INVALID_HANDLE_VALUE) return false;
    port_ = CreateIoCompletionPort(file_, nullptr, 1, 1);
    query_remove_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    event_ev_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!port_ || !query_remove_event_ || !event_ev_) {
        close();
        return false;
    }
    CM_NOTIFY_FILTER filter{};
    filter.cbSize = sizeof(filter);
    filter.FilterType = CM_NOTIFY_FILTER_TYPE_DEVICEHANDLE;
    filter.u.DeviceHandle.hTarget = file_;
    if (CM_Register_Notification(&filter, this, on_notify, &notify_) != CR_SUCCESS) {
        close();
        return false;
    }
    return true;
}

void WinDeviceDriver::close() {
    if (file_ != INVALID_HANDLE_VALUE) {
        if (event_pending_) CancelIoEx(file_, &event_io_);
        if (media_pending_) CancelIoEx(file_, &media_io_);
        CloseHandle(file_);
        file_ = INVALID_HANDLE_VALUE;
        if (event_pending_ && event_ev_) {
            (void)WaitForSingleObject(event_ev_, 5000);
            event_pending_ = false;
        }
        if (media_pending_ && port_) {
            DWORD bytes = 0;
            ULONG_PTR key = 0;
            OVERLAPPED* done = nullptr;
            (void)GetQueuedCompletionStatus(port_, &bytes, &key, &done, 5000);
            media_pending_ = false;
        }
    }
    if (notify_) {
        CM_Unregister_Notification(notify_);
        notify_ = nullptr;
    }
    if (port_) {
        CloseHandle(port_);
        port_ = nullptr;
    }
    if (event_ev_) {
        CloseHandle(event_ev_);
        event_ev_ = nullptr;
    }
    if (query_remove_event_) {
        CloseHandle(query_remove_event_);
        query_remove_event_ = nullptr;
    }
    event_in_.clear();
    event_out_.clear();
    media_token_ = 0;
    media_buf_.clear();
}

bool WinDeviceDriver::query_remove_pending() const {
    return query_remove_event_ && WaitForSingleObject(query_remove_event_, 0) == WAIT_OBJECT_0;
}

WHBT_RESULT WinDeviceDriver::map_win32(DWORD error) {
    switch (error) {
    case ERROR_SUCCESS: return WhbtOk;
    case ERROR_ACCESS_DENIED: return WhbtDenied;
    case ERROR_BUSY:
    case ERROR_SHARING_VIOLATION: return WhbtBusy;
    case ERROR_INVALID_FUNCTION: return WhbtUnknownCode;
    case ERROR_INVALID_USER_BUFFER:
    case ERROR_INSUFFICIENT_BUFFER:
    case ERROR_BAD_LENGTH: return WhbtBadSize;
    case ERROR_REVISION_MISMATCH: return WhbtBadVersion;
    case ERROR_INVALID_HANDLE: return WhbtWrongSession;
    case ERROR_NOT_FOUND: return WhbtStale;
    case ERROR_OPERATION_ABORTED: return WhbtCancelled;
    case ERROR_DEVICE_REMOVED:
    case ERROR_DEV_NOT_EXIST:
    case ERROR_FILE_NOT_FOUND:
    case ERROR_NOT_READY: return WhbtNotReady;
    default: return WhbtFailed;
    }
}

WHBT_RESULT WinDeviceDriver::sync_ioctl(DWORD code, const Buffer& input, Buffer* output, DWORD* returned) {
    if (file_ == INVALID_HANDLE_VALUE || removed_) return WhbtNotReady;
    HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ev) return WhbtFailed;
    OVERLAPPED ov{};
    // Low bit suppresses IOCP completion for synchronous helper calls on the shared handle.
    ov.hEvent = reinterpret_cast<HANDLE>(reinterpret_cast<ULONG_PTR>(ev) | 1);
    DWORD bytes = 0;
    BOOL ok = DeviceIoControl(
        file_, code, const_cast<UINT8*>(input.data()), static_cast<DWORD>(input.size()),
        output ? output->data() : nullptr, output ? static_cast<DWORD>(output->size()) : 0,
        &bytes, &ov);
    DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    if (err == ERROR_IO_PENDING) {
        if (WaitForSingleObject(ev, WHBT_LAB_TIMEOUT_MS + 5000) != WAIT_OBJECT_0) {
            CancelIoEx(file_, &ov);
            WaitForSingleObject(ev, 5000);
            CloseHandle(ev);
            return WhbtFailed;
        }
        ok = GetOverlappedResult(file_, &ov, &bytes, FALSE);
        err = ok ? ERROR_SUCCESS : GetLastError();
    }
    CloseHandle(ev);
    if (returned) *returned = bytes;
    if (err == ERROR_DEVICE_REMOVED || err == ERROR_DEV_NOT_EXIST || err == ERROR_FILE_NOT_FOUND) {
        removed_ = true;
    }
    return map_win32(err);
}

WHBT_RESULT WinDeviceDriver::query(WHBT_STATUS& status) {
    Buffer out(sizeof(WHBT_STATUS), 0);
    DWORD returned = 0;
    const auto res = sync_ioctl(WHBT_QUERY, request(), &out, &returned);
    if (res != WhbtOk) return res;
    return decode_status(out, returned, status) ? WhbtOk : WhbtFailed;
}

WHBT_RESULT WinDeviceDriver::poll_event(UINT64 session, WHBT_STATUS& status) {
    if (file_ == INVALID_HANDLE_VALUE || removed_) return WhbtNotReady;
    if (query_remove_pending()) {
        removed_ = true;
        return WhbtNotReady;
    }
    if (event_pending_) {
        if (WaitForSingleObject(event_ev_, 0) == WAIT_TIMEOUT) return WhbtEmpty;
        DWORD returned = 0;
        const BOOL ok = GetOverlappedResult(file_, &event_io_, &returned, FALSE);
        const DWORD err = ok ? ERROR_SUCCESS : GetLastError();
        event_pending_ = false;
        if (err == ERROR_DEVICE_REMOVED || err == ERROR_DEV_NOT_EXIST || err == ERROR_FILE_NOT_FOUND) {
            removed_ = true;
            return WhbtNotReady;
        }
        if (err != ERROR_SUCCESS) return map_win32(err);
        return decode_status(event_out_, returned, status) ? WhbtOk : WhbtFailed;
    }
    ResetEvent(event_ev_);
    event_in_ = request(session);
    event_out_.assign(sizeof(WHBT_STATUS), 0);
    event_io_ = {};
    event_io_.hEvent = reinterpret_cast<HANDLE>(reinterpret_cast<ULONG_PTR>(event_ev_) | 1);
    DWORD returned = 0;
    const BOOL ok = DeviceIoControl(
        file_, WHBT_WAIT_EVENT, event_in_.data(), static_cast<DWORD>(event_in_.size()),
        event_out_.data(), static_cast<DWORD>(event_out_.size()), &returned, &event_io_);
    const DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    if (err == ERROR_IO_PENDING) {
        event_pending_ = true;
        return WhbtEmpty;
    }
    if (err == ERROR_DEVICE_REMOVED || err == ERROR_DEV_NOT_EXIST || err == ERROR_FILE_NOT_FOUND) {
        removed_ = true;
        return WhbtNotReady;
    }
    if (err != ERROR_SUCCESS) return map_win32(err);
    return decode_status(event_out_, returned, status) ? WhbtOk : WhbtFailed;
}

WHBT_RESULT WinDeviceDriver::open_signal(UINT64 session) {
    return sync_ioctl(WHBT_OPEN_SIGNAL, request(session), nullptr, nullptr);
}

WHBT_RESULT WinDeviceDriver::close_signal(UINT64 session) {
    return sync_ioctl(WHBT_CLOSE_SIGNAL, request(session), nullptr, nullptr);
}

WHBT_RESULT WinDeviceDriver::open_media(UINT64 session) {
    return sync_ioctl(WHBT_OPEN_MEDIA, request(session), nullptr, nullptr);
}

WHBT_RESULT WinDeviceDriver::close_media(UINT64 session, UINT16 media_cid) {
    return sync_ioctl(WHBT_CLOSE_MEDIA, request(session, media_cid), nullptr, nullptr);
}

WHBT_RESULT WinDeviceDriver::read_signal(UINT64 session, UINT16 signal_cid, Buffer& sdu) {
    Buffer out(WHBT_MAX_SIGNAL, 0);
    DWORD returned = 0;
    const auto res = sync_ioctl(WHBT_READ_SIGNAL, request(session, signal_cid), &out, &returned);
    if (res != WhbtOk) return res;
    sdu.assign(out.begin(), out.begin() + static_cast<ptrdiff_t>(returned));
    return WhbtOk;
}

WHBT_RESULT WinDeviceDriver::send_signal(UINT64 session, UINT16 signal_cid, const Buffer& sdu) {
    auto buf = request(session, signal_cid, 0, sdu);
    if (buf.empty()) return WhbtBadSize;
    return sync_ioctl(WHBT_SEND_SIGNAL, buf, nullptr, nullptr);
}

WHBT_RESULT WinDeviceDriver::submit_media(UINT64 session, UINT16 media_cid,
                                          UINT64 token, const Buffer& rtp) {
    if (file_ == INVALID_HANDLE_VALUE || removed_) return WhbtNotReady;
    if (media_pending_) return WhbtBusy;
    media_buf_ = request(session, media_cid, token, rtp);
    if (media_buf_.empty()) return WhbtBadSize;
    media_io_ = {};
    DWORD returned = 0;
    const BOOL ok = DeviceIoControl(
        file_, WHBT_SEND_MEDIA, media_buf_.data(), static_cast<DWORD>(media_buf_.size()),
        nullptr, 0, &returned, &media_io_);
    const DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    if (err == ERROR_IO_PENDING) {
        media_pending_ = true;
        media_token_ = token;
        return WhbtPending;
    }
    if (err == ERROR_DEVICE_REMOVED || err == ERROR_DEV_NOT_EXIST || err == ERROR_FILE_NOT_FOUND) {
        removed_ = true;
    }
    return map_win32(err);
}

WHBT_RESULT WinDeviceDriver::cancel_media(UINT64 session, UINT16 media_cid, UINT64 token) {
    return sync_ioctl(WHBT_CANCEL, request(session, media_cid, token), nullptr, nullptr);
}

WHBT_RESULT WinDeviceDriver::poll_media(UINT64& token) {
    token = 0;
    if (!media_pending_ || !port_) return removed_ ? WhbtNotReady : WhbtEmpty;
    DWORD bytes = 0;
    ULONG_PTR key = 0;
    OVERLAPPED* completed = nullptr;
    const BOOL ok = GetQueuedCompletionStatus(port_, &bytes, &key, &completed, 0);
    const DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    if (!completed && err == WAIT_TIMEOUT) return WhbtEmpty;
    if (completed != &media_io_) return WhbtFailed;
    token = media_token_;
    media_pending_ = false;
    media_token_ = 0;
    if (err == ERROR_DEVICE_REMOVED || err == ERROR_DEV_NOT_EXIST || err == ERROR_FILE_NOT_FOUND) {
        removed_ = true;
        return WhbtNotReady;
    }
    return map_win32(err);
}

// ---- ServiceEngine --------------------------------------------------------

ServiceEngine::ServiceEngine(bool enable_abr, std::function<a2dp::L2capLink::Time()> clock)
    : pcm_(PcmRingBuffer::kHighQualityFrames), link_(enable_abr, std::move(clock)) {
    snapshot_.abr_enabled = enable_abr;
}

bool ServiceEngine::attach(ServiceDriver& driver, bool initiate) {
    detach();
    driver_ = &driver;
    initiate_ = initiate;
    WHBT_STATUS st{};
    if (driver_->query(st) != WhbtOk) {
        driver_ = nullptr;
        snapshot_.state = ConnectionState::ServiceUnavailable;
        ++snapshot_.snapshot_seq;
        return false;
    }
    status_ = st;
    last_confirmed_codec_ = A2DP_SEL_NONE;
    last_bitrate_kbps_ = 0;
    if (st.signal_cid) {
        handle_status_change(st);
    } else if (initiate_) {
        const auto res = driver_->open_signal(st.session);
        if (res != WhbtOk && res != WhbtBusy) {
            detach();
            return false;
        }
    }
    update_snapshot();
    return true;
}

void ServiceEngine::detach() {
    if (driver_ && status_.session) {
        if (in_flight_ && status_.media_cid) {
            (void)driver_->cancel_media(status_.session, status_.media_cid, in_flight_kernel_token_);
        }
    }
    link_.disconnect();
    pcm_.clear();
    driver_ = nullptr;
    status_ = {};
    signal_connected_ = false;
    media_requested_driver_ = false;
    media_connected_ = false;
    in_flight_ = false;
    in_flight_kernel_token_ = 0;
    in_flight_link_token_ = 0;
    next_kernel_token_ = 0;
    last_bitrate_kbps_ = 0;
    last_confirmed_codec_ = A2DP_SEL_NONE;
    update_snapshot();
}

void ServiceEngine::set_profile(ListeningProfile profile) {
    snapshot_.profile = profile;
    pcm_.set_capacity(profile == ListeningProfile::LowLatency
                          ? PcmRingBuffer::kLowLatencyFrames
                          : PcmRingBuffer::kHighQualityFrames);
    ++snapshot_.snapshot_seq;
}

void ServiceEngine::set_requested_codec(a2dp_codec_id codec) {
    snapshot_.requested_codec = codec;
    snapshot_.pending_renegotiation =
        (snapshot_.active_codec != A2DP_SEL_NONE && snapshot_.active_codec != codec);
    ++snapshot_.snapshot_seq;
}

size_t ServiceEngine::push_pcm(const int16_t* stereo_pcm, size_t frames, uint32_t sample_rate) {
    if (!driver_ || driver_->removed() || link_.session().state() != AVDTP_SRC_STREAMING) {
        return 0;
    }
    if (sample_rate != link_.session().config().sample_rate) {
        return 0;
    }
    input_sample_rate_ = sample_rate;
    return pcm_.push(stereo_pcm, frames);
}

void ServiceEngine::handle_status_change(const WHBT_STATUS& st) {
    const UINT16 prevSig = status_.signal_cid;
    const UINT16 prevMedia = status_.media_cid;
    status_ = st;

    if (!st.signal_cid && prevSig) {
        // Signaling dropped: tear down the session and wipe unread PCM.
        link_.disconnect();
        pcm_.clear();
        signal_connected_ = false;
        media_requested_driver_ = false;
        media_connected_ = false;
        in_flight_ = false;
        last_bitrate_kbps_ = 0;
        return;
    }

    if (st.signal_cid && !signal_connected_) {
        const a2dp::Channel sig{AVDTP_PSM, st.signal_cid, st.signal_cid, st.signal_mtu};
        signal_connected_ = link_.connect(sig, initiate_);
    }

    if (st.media_cid && !media_connected_ && link_.media_request()) {
        const a2dp::Channel media{AVDTP_PSM, st.media_cid, st.media_cid, st.media_mtu};
        media_connected_ = link_.attach_media(link_.media_request(), media, link_.initiate_media());
        if (!media_connected_ && driver_) {
            (void)driver_->close_media(status_.session, st.media_cid);
        }
    } else if (!st.media_cid && prevMedia) {
        media_connected_ = false;
        media_requested_driver_ = false;
        in_flight_ = false;
        pcm_.clear();
    }
}

uint32_t ServiceEngine::estimate_target_bitrate_kbps(const Buffer& rtp) const {
    const auto& cfg = link_.session().config();
    if (cfg.codec == A2DP_SEL_LDAC && rtp.size() >= 16 && rtp[13] == 0xaa) {
        const unsigned hdr = (rtp[14] << 8) | rtp[15];
        const unsigned frame_bytes = ((hdr >> 2) & 511u) + 4u;
        const unsigned samples_per_frame = cfg.sample_rate > 48000 ? 256u : 128u;
        // bits/s = frame_bytes * 8 * sample_rate / samples_per_frame
        return static_cast<uint32_t>(
            (static_cast<uint64_t>(frame_bytes) * 8ull * cfg.sample_rate) /
            (static_cast<uint64_t>(samples_per_frame) * 1000ull));
    }
    if (cfg.codec == A2DP_SEL_SBC) {
        return cfg.sample_rate == 44100 ? 328u : 345u;
    }
    return 0;
}

void ServiceEngine::update_snapshot(const std::string& fallback_reason_hint) {
    snapshot_.session_id = status_.session;
    snapshot_.tx_stats = link_.session().tx_stats();
    snapshot_.pcm_underruns = pcm_.underrun_events();
    snapshot_.pcm_overruns = pcm_.overrun_frames();

    if (!driver_ || driver_->removed()) {
        snapshot_.state = ConnectionState::Disconnected;
        snapshot_.active_codec = A2DP_SEL_NONE;
        snapshot_.sample_rate = 0;
        snapshot_.target_bitrate_kbps = 0;
        snapshot_.pending_renegotiation = false;
        ++snapshot_.snapshot_seq;
        return;
    }

    const auto st = link_.session().state();
    const auto active = link_.session().active_codec();
    if (st == AVDTP_SRC_STREAMING) {
        snapshot_.state = ConnectionState::Streaming;
        snapshot_.sample_rate = link_.session().config().sample_rate;
    } else if (signal_connected_ && st == AVDTP_SRC_IDLE) {
        snapshot_.state = ConnectionState::ConnectedIdle;
        snapshot_.sample_rate = 0;
    } else if (signal_connected_ || status_.signal_cid) {
        snapshot_.state = ConnectionState::Negotiating;
        snapshot_.sample_rate = link_.session().config().sample_rate;
    } else {
        snapshot_.state = ConnectionState::Disconnected;
        snapshot_.sample_rate = 0;
    }

    snapshot_.active_codec = active;
    snapshot_.target_bitrate_kbps = (active != A2DP_SEL_NONE) ? last_bitrate_kbps_ : 0;
    if (!fallback_reason_hint.empty()) {
        snapshot_.fallback_reason = fallback_reason_hint;
    } else if (active == A2DP_SEL_SBC && snapshot_.requested_codec == A2DP_SEL_LDAC &&
               snapshot_.fallback_reason.empty()) {
        snapshot_.fallback_reason = "LDAC unavailable or rejected by sink";
    }
    snapshot_.pending_renegotiation =
        (active != A2DP_SEL_NONE && active != snapshot_.requested_codec &&
         snapshot_.fallback_reason.empty());

    // Emit at most one notification per confirmed active codec switch on this session.
    if (active != A2DP_SEL_NONE) {
        if (last_confirmed_codec_ != A2DP_SEL_NONE && active != last_confirmed_codec_) {
            if (last_notified_session_ != status_.session || last_notified_codec_ != active) {
                notifications_.push_back({
                    status_.session, last_confirmed_codec_, active, snapshot_.fallback_reason
                });
                last_notified_session_ = status_.session;
                last_notified_codec_ = active;
            }
        }
        last_confirmed_codec_ = active;
    }
    ++snapshot_.snapshot_seq;
}

bool ServiceEngine::step() {
    if (!driver_) return false;
    if (driver_->removed()) {
        on_device_removed();
        return false;
    }

    // 1. Poll channel state updates from kernel.
    WHBT_STATUS updated{};
    const auto ev = driver_->poll_event(status_.session, updated);
    if (ev == WhbtNotReady && driver_->removed()) {
        on_device_removed();
        return false;
    }
    if (ev == WhbtOk) {
        handle_status_change(updated);
    }

    // 2. Poll completed async media transfers.
    if (in_flight_) {
        UINT64 done_token = 0;
        const auto mres = driver_->poll_media(done_token);
        if (mres == WhbtNotReady && driver_->removed()) {
            on_device_removed();
            return false;
        }
        if (mres != WhbtEmpty) {
            const UINT64 link_token = in_flight_link_token_;
            in_flight_ = false;
            in_flight_kernel_token_ = 0;
            in_flight_link_token_ = 0;
            if (mres == WhbtOk) {
                (void)link_.complete(link_token, true);
            } else {
                (void)link_.complete(link_token, false);
            }
        }
    }

    // 3. Pump incoming AVDTP signaling SDUs from driver into L2capLink.
    if (status_.signal_cid) {
        for (int i = 0; i < 16; ++i) {
            Buffer sdu;
            const auto r = driver_->read_signal(status_.session, status_.signal_cid, sdu);
            if (r == WhbtOk) {
                if (!link_.receive(status_.signal_cid, sdu.data(), sdu.size())) {
                    (void)driver_->close_signal(status_.session);
                    break;
                }
            } else if (r == WhbtEmpty) {
                break;
            } else if (driver_->removed()) {
                on_device_removed();
                return false;
            } else {
                break;
            }
        }
    }

    // 4. Advance link timers (signaling timeout, media timeout, ABR tick).
    link_.dispatch();

    // 5. Initiate outbound media channel open when AVDTP enters WAIT_MEDIA.
    if (status_.signal_cid && !status_.media_cid && !media_requested_driver_ &&
        link_.media_request() && link_.initiate_media() &&
        link_.session().state() == AVDTP_SRC_WAIT_MEDIA) {
        if (driver_->open_media(status_.session) == WhbtOk) {
            media_requested_driver_ = true;
        }
    }

    // 6. Close driver media channel if AVDTP left STREAMING/OPEN and dropped media_request.
    if (status_.media_cid && !link_.media_request() && media_connected_) {
        if (in_flight_) {
            (void)driver_->cancel_media(status_.session, status_.media_cid, in_flight_kernel_token_);
        }
        (void)driver_->close_media(status_.session, status_.media_cid);
        media_connected_ = false;
        media_requested_driver_ = false;
    }

    // 7. Feed bounded PCM frames into encoder while streaming.
    if (link_.session().state() == AVDTP_SRC_STREAMING && pcm_.size() > 0) {
        const size_t chunk = std::min<size_t>(pcm_.size(), 960);
        std::vector<int16_t> temp(chunk * 2);
        const size_t got = pcm_.pop(temp.data(), chunk);
        if (got > 0) {
            (void)link_.write(temp.data(), got, link_.session().config().sample_rate);
        }
    }

    // 8. Drain outgoing signaling and submit at most one in-flight RTP media buffer.
    for (int i = 0; i < 32; ++i) {
        a2dp::Sdu tx{};
        if (!link_.take(tx)) break;
        if (!tx.token) {
            if (!status_.signal_cid) break;
            if (driver_->send_signal(status_.session, status_.signal_cid, tx.bytes) != WhbtOk) {
                break;
            }
        } else {
            if (!status_.media_cid || in_flight_) break;
            const UINT64 ktok = ++next_kernel_token_;
            const auto sres = driver_->submit_media(status_.session, status_.media_cid, ktok, tx.bytes);
            if (sres == WhbtPending) {
                in_flight_ = true;
                in_flight_kernel_token_ = ktok;
                in_flight_link_token_ = tx.token;
                last_bitrate_kbps_ = estimate_target_bitrate_kbps(tx.bytes);
            } else if (sres == WhbtOk) {
                last_bitrate_kbps_ = estimate_target_bitrate_kbps(tx.bytes);
                (void)link_.complete(tx.token, true);
            } else {
                (void)link_.complete(tx.token, false);
            }
            break;
        }
    }

    update_snapshot();
    return true;
}

bool ServiceEngine::suspend() {
    if (!driver_) return false;
    pcm_.clear();
    const bool ok = link_.suspend();
    update_snapshot();
    return ok;
}

bool ServiceEngine::resume() {
    if (!driver_) return false;
    const bool ok = link_.resume();
    update_snapshot();
    return ok;
}

bool ServiceEngine::close() {
    if (!driver_) return false;
    // Drain any buffered PCM into the encoder before issuing AVDTP Close.
    while (link_.session().state() == AVDTP_SRC_STREAMING && pcm_.size() > 0) {
        const size_t chunk = std::min<size_t>(pcm_.size(), 960);
        std::vector<int16_t> temp(chunk * 2);
        const size_t got = pcm_.pop(temp.data(), chunk);
        if (!got || !link_.write(temp.data(), got, link_.session().config().sample_rate)) break;
    }
    const bool ok = link_.close();
    update_snapshot();
    return ok;
}

void ServiceEngine::on_device_removed() {
    link_.disconnect();
    pcm_.clear();
    signal_connected_ = false;
    media_requested_driver_ = false;
    media_connected_ = false;
    in_flight_ = false;
    in_flight_kernel_token_ = 0;
    in_flight_link_token_ = 0;
    last_bitrate_kbps_ = 0;
    last_confirmed_codec_ = A2DP_SEL_NONE;
    status_ = {};
    update_snapshot();
}

bool ServiceEngine::take_notification(CodecNotification& out) {
    if (notifications_.empty()) return false;
    out = std::move(notifications_.front());
    notifications_.pop_front();
    return true;
}

} // namespace whbt

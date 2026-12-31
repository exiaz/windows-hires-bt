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
    status_read_.event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    signal_read_.event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    channel_open_.event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!port_ || !query_remove_event_ || !status_read_.event || !signal_read_.event || !channel_open_.event) {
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
        CancelIoEx(file_, nullptr);
        for (auto* read : {&status_read_, &signal_read_, &channel_open_}) {
            if (read->pending) {
                DWORD ignored = 0;
                (void)GetOverlappedResult(file_, &read->io, &ignored, TRUE);
                read->pending = false;
            }
        }
        if (media_pending_ && port_) {
            DWORD bytes = 0;
            ULONG_PTR key = 0;
            OVERLAPPED* done = nullptr;
            (void)GetQueuedCompletionStatus(port_, &bytes, &key, &done, INFINITE);
            media_pending_ = false;
        }
        CloseHandle(file_);
        file_ = INVALID_HANDLE_VALUE;
    }
    if (notify_) {
        CM_Unregister_Notification(notify_);
        notify_ = nullptr;
    }
    if (port_) {
        CloseHandle(port_);
        port_ = nullptr;
    }
    for (auto* read : {&status_read_, &signal_read_, &channel_open_}) {
        if (read->event) CloseHandle(read->event);
        *read = {};
    }
    if (query_remove_event_) {
        CloseHandle(query_remove_event_);
        query_remove_event_ = nullptr;
    }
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
            (void)GetOverlappedResult(file_, &ov, &bytes, TRUE);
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
    DWORD bytes = 0;
    if (channel_open_.pending) {
        const auto opened = poll_ioctl(channel_open_, 0, session, 0, 0, bytes);
        if (opened == WhbtEmpty) return WhbtEmpty;
        if (opened != WhbtOk && opened != WhbtBusy) {
            removed_ = true;
            return WhbtNotReady;
        }
    }
    const auto result = poll_ioctl(status_read_, WHBT_WAIT_EVENT, session, 0, sizeof(status), bytes);
    if (result != WhbtOk) return result;
    return decode_status(status_read_.output, bytes, status) ? WhbtOk : WhbtFailed;
}

WHBT_RESULT WinDeviceDriver::poll_ioctl(PendingIo& read, DWORD code, UINT64 session, UINT16 cid,
                                        DWORD capacity, DWORD& returned) {
    if (file_ == INVALID_HANDLE_VALUE || removed_) return WhbtNotReady;
    auto failed = [this](DWORD err) {
        if (err == ERROR_DEVICE_REMOVED || err == ERROR_DEV_NOT_EXIST || err == ERROR_FILE_NOT_FOUND)
            removed_ = true;
        return map_win32(err);
    };
    if (read.pending) {
        if (WaitForSingleObject(read.event, 0) == WAIT_TIMEOUT) return WhbtEmpty;
        read.pending = false;
        const BOOL ok = GetOverlappedResult(file_, &read.io, &returned, FALSE);
        if (!ok) return failed(GetLastError());
        if (read.input != request(session, cid)) return WhbtStale;
    } else {
        ResetEvent(read.event);
        read.io = {};
        read.io.hEvent = reinterpret_cast<HANDLE>(reinterpret_cast<ULONG_PTR>(read.event) | 1);
        read.input = request(session, cid);
        read.output.resize(capacity);
        if (!DeviceIoControl(file_, code, read.input.data(), static_cast<DWORD>(read.input.size()),
                             read.output.data(), capacity, &returned, &read.io)) {
            const DWORD err = GetLastError();
            if (err != ERROR_IO_PENDING) return failed(err);
            read.pending = true;
            return WhbtEmpty;
        }
    }
    return returned <= capacity ? WhbtOk : WhbtBadSize;
}

WHBT_RESULT WinDeviceDriver::begin_open(DWORD code, UINT64 session) {
    if (channel_open_.pending) return WhbtBusy;
    DWORD bytes = 0;
    const auto result = poll_ioctl(channel_open_, code, session, 0, 0, bytes);
    // The status event confirms the channel and MTU after the BRB completes.
    return result == WhbtEmpty ? WhbtOk : result;
}

WHBT_RESULT WinDeviceDriver::open_signal(UINT64 session) {
    return begin_open(WHBT_OPEN_SIGNAL, session);
}

WHBT_RESULT WinDeviceDriver::close_signal(UINT64 session) {
    return sync_ioctl(WHBT_CLOSE_SIGNAL, request(session), nullptr, nullptr);
}

WHBT_RESULT WinDeviceDriver::open_media(UINT64 session) {
    return begin_open(WHBT_OPEN_MEDIA, session);
}

WHBT_RESULT WinDeviceDriver::close_media(UINT64 session, UINT16 media_cid) {
    return sync_ioctl(WHBT_CLOSE_MEDIA, request(session, media_cid), nullptr, nullptr);
}

WHBT_RESULT WinDeviceDriver::read_signal(UINT64 session, UINT16 signal_cid, Buffer& sdu) {
    DWORD returned = 0;
    const auto res = poll_ioctl(signal_read_, WHBT_READ_SIGNAL, session, signal_cid, WHBT_MAX_SIGNAL, returned);
    if (res != WhbtOk) return res;
    const auto& out = signal_read_.output;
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
    if (media_pending_) {
        // A closed channel may still owe an IOCP completion for the previous token.
        UINT64 discarded = 0;
        if (poll_media(discarded) == WhbtEmpty || media_pending_) return WhbtBusy;
        if (removed_) return WhbtNotReady;
    }
    media_buf_ = request(session, media_cid, token, rtp);
    if (media_buf_.empty()) return WhbtBadSize;
    media_io_ = {};
    media_io_.hEvent = wake_;
    DWORD returned = 0;
    const BOOL ok = DeviceIoControl(
        file_, WHBT_SEND_MEDIA, media_buf_.data(), static_cast<DWORD>(media_buf_.size()),
        nullptr, 0, &returned, &media_io_);
    const DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    // Even synchronous success queues a completion on this IOCP.
    if (ok || err == ERROR_IO_PENDING) {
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

namespace {
EngineConfig make_legacy_engine_config(bool enable_abr) {
    EngineConfig cfg{};
    cfg.codec.enable_abr = enable_abr;
    return cfg;
}

ldac::AbrThresholds thresholds_for_profile(ListeningProfile profile) noexcept {
    if (profile == ListeningProfile::LowLatency) {
        return {4u, 3u, 1u};
    }
    return {6u, 4u, 2u};
}
} // namespace

ServiceEngine::ServiceEngine(bool enable_abr, std::function<a2dp::L2capLink::Time()> clock)
    : ServiceEngine(make_legacy_engine_config(enable_abr), std::move(clock)) {}

ServiceEngine::ServiceEngine(const EngineConfig& config, std::function<a2dp::L2capLink::Time()> clock)
    : config_(config),
      now_(clock ? clock : a2dp::L2capLink::Clock::now),
      pcm_(PcmRingBuffer::kHighQualityFrames),
      link_(config.codec, now_) {
    snapshot_.abr_enabled = config_.codec.enable_abr;
    snapshot_.requested_codec = config_.codec.allow_ldac ? A2DP_SEL_LDAC : A2DP_SEL_SBC;
}

void ServiceEngine::apply_profile_capacity(uint32_t rate) {
    const uint32_t effective_rate = rate ? rate : 48000u;
    const uint32_t duration_ms = (snapshot_.profile == ListeningProfile::LowLatency) ? 20u : 40u;
    pcm_target_ = FloatPcmRingBuffer::frames_for_ms(effective_rate, duration_ms);
    // Step 7 keeps the level below the target. The second half only takes the audio
    // that arrives at once after a late wake of this thread.
    pcm_.set_capacity(config_.enable_realtime_pacing ? pcm_target_ * 2u : pcm_target_);
}

void ServiceEngine::arm_resume_fade(uint32_t rate) {
    fade_in_total_ = rate ? static_cast<size_t>((static_cast<uint64_t>(rate) * 5ull) / 1000ull) : 0u;
    fade_in_pos_ = 0u;
}

void ServiceEngine::apply_fade_in(float* stereo_f32, size_t frames) {
    if (!stereo_f32 || fade_in_pos_ >= fade_in_total_ || fade_in_total_ == 0u) return;
    const size_t n = (std::min)(frames, fade_in_total_ - fade_in_pos_);
    for (size_t i = 0; i < n; ++i) {
        const float gain = static_cast<float>(fade_in_pos_ + i + 1u) / static_cast<float>(fade_in_total_);
        stereo_f32[i * 2u] *= gain;
        stereo_f32[i * 2u + 1u] *= gain;
    }
    fade_in_pos_ += n;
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
    prev_reported_bitrate_kbps_ = 0;
    prev_bitrate_codec_ = A2DP_SEL_NONE;
    ldac_consecutive_aborts_ = 0;
    ldac_healthy_packets_ = 0;
    fallback_reason_pending_.clear();
    snapshot_.fallback_reason.clear();
    snapshot_.bitrate_change_count = 0;
    if (st.signal_cid) {
        handle_status_change(st);
    } else if (initiate_ && !open_signal()) {
        detach();
        return false;
    }
    update_snapshot();
    return true;
}

bool ServiceEngine::open_signal() {
    if (!driver_ || driver_->removed()) return false;
    if (status_.signal_cid) return true;
    const auto res = driver_->open_signal(status_.session);
    return res == WhbtOk || res == WhbtBusy; // Busy: an open is already in progress.
}

void ServiceEngine::detach() {
    if (driver_ && status_.session) {
        if (in_flight_ && status_.media_cid) {
            (void)driver_->cancel_media(status_.session, status_.media_cid, in_flight_kernel_token_);
        }
    }
    link_.disconnect();
    pcm_.clear();
    resampler_.reset();
    pacer_.stop();
    driver_ = nullptr;
    status_ = {};
    signal_connected_ = false;
    media_requested_driver_ = 0;
    media_connected_ = false;
    in_flight_ = false;
    pending_renegotiate_ = false;
    idle_suspended_ = false;
    has_silence_since_ = false;
    ldac_consecutive_aborts_ = 0;
    ldac_healthy_packets_ = 0;
    fallback_reason_pending_.clear();
    in_flight_kernel_token_ = 0;
    in_flight_link_token_ = 0;
    next_kernel_token_ = 0;
    last_bitrate_kbps_ = 0;
    prev_reported_bitrate_kbps_ = 0;
    prev_bitrate_codec_ = A2DP_SEL_NONE;
    last_confirmed_codec_ = A2DP_SEL_NONE;
    update_snapshot();
}

void ServiceEngine::set_profile(ListeningProfile profile) {
    snapshot_.profile = profile;
    const uint32_t rate = link_.session().state() == AVDTP_SRC_STREAMING
                              ? link_.session().config().sample_rate
                              : 48000u;
    apply_profile_capacity(rate);
    config_.codec.ldac_abr_thresholds = thresholds_for_profile(profile);
    config_.codec.sbc_max_frames_per_packet = (profile == ListeningProfile::LowLatency) ? 4u : 15u;
    link_.set_preferences(config_.codec);
    ++snapshot_.snapshot_seq;
}

void ServiceEngine::set_requested_codec(a2dp_codec_id codec) {
    snapshot_.requested_codec = codec;
    config_.codec.allow_ldac = (codec != A2DP_SEL_SBC);
    link_.set_preferences(config_.codec);
    snapshot_.pending_renegotiation =
        (snapshot_.active_codec != A2DP_SEL_NONE && snapshot_.active_codec != codec);
    ++snapshot_.snapshot_seq;
}

void ServiceEngine::set_codec_preferences(const a2dp::CodecPreferences& prefs, bool renegotiate_now) {
    config_.codec = prefs;
    snapshot_.abr_enabled = prefs.enable_abr;
    snapshot_.requested_codec = prefs.allow_ldac ? A2DP_SEL_LDAC : A2DP_SEL_SBC;
    snapshot_.fallback_reason.clear();
    fallback_reason_pending_.clear();
    ldac_consecutive_aborts_ = 0;
    link_.set_preferences(prefs);
    if (renegotiate_now) {
        (void)request_renegotiation();
    } else {
        update_snapshot();
    }
}

bool ServiceEngine::set_ldac_quality(ldac::Quality quality) {
    config_.codec.ldac_quality = quality;
    const bool ok = link_.set_ldac_quality(quality);
    update_snapshot();
    return ok;
}

bool ServiceEngine::request_renegotiation() {
    if (!driver_ || !status_.signal_cid) return false;
    const auto st = link_.session().state();
    if (st == AVDTP_SRC_IDLE || st == AVDTP_SRC_FAILED) {
        if (status_.media_cid || media_connected_) {
            pending_renegotiate_ = true;
            return true;
        }
        pending_renegotiate_ = false;
        const bool ok = link_.renegotiate();
        update_snapshot();
        return ok;
    }
    pending_renegotiate_ = true;
    idle_suspended_ = false;
    const bool ok = close();
    update_snapshot();
    return ok;
}

size_t ServiceEngine::push_pcm(const int16_t* stereo_pcm, size_t frames, uint32_t sample_rate) {
    return push_pcm_ex(stereo_pcm, frames, sample_rate, PcmFormat::S16LE);
}

size_t ServiceEngine::push_pcm_ex(const void* stereo_pcm, size_t frames,
                                  uint32_t sample_rate, PcmFormat format) {
    if (!driver_ || driver_->removed() || !stereo_pcm || !frames || !sample_rate) {
        return 0;
    }
    const auto st = link_.session().state();
    const bool wake = st == AVDTP_SRC_OPEN && idle_suspended_;
    if (!wake && st != AVDTP_SRC_STARTING && st != AVDTP_SRC_STREAMING) {
        return 0;
    }
    const uint32_t target_rate = link_.session().config().sample_rate;
    if (!target_rate) return 0;
    if (!config_.enable_resampling && sample_rate != target_rate) {
        return 0;
    }

    input_sample_rate_ = sample_rate;
    input_format_ = format;
    convert_scratch_.resize(frames * 2u);
    convert_stereo_to_f32(stereo_pcm, format, frames, convert_scratch_.data());

    if (wake) {
        // Wake from idle auto-suspend, or from a stop by the headset, on non-silent audio arrival.
        if (now_() < resume_after_ || is_silence_f32(convert_scratch_.data(), frames)) return 0;
        if (!link_.resume()) return 0;
        idle_suspended_ = false;
        has_silence_since_ = false;
        arm_resume_fade(target_rate);
    } else if (config_.idle_suspend_ms > 0u) {
        if (!is_silence_f32(convert_scratch_.data(), frames)) {
            has_silence_since_ = false;
        } else if (!has_silence_since_) {
            has_silence_since_ = true;
            silence_since_ = now_();
        }
    }

    if (!resampler_.configure(sample_rate, target_rate)) return 0;
    const float* out = convert_scratch_.data();
    size_t out_frames = frames;
    if (resampler_.is_resampling()) {
        resample_scratch_.clear();
        out_frames = resampler_.process(convert_scratch_.data(), frames, resample_scratch_);
        out = resample_scratch_.data();
    }
    if (!out_frames) return 0;
    if (st != AVDTP_SRC_STREAMING) {
        // The headset did not confirm Start yet. Keep only the newest audio, up to half of the target.
        // Playback then starts without a gap and with space for capture jitter.
        const size_t limit = pcm_target_ / 2u;
        if (out_frames > limit) {
            out += (out_frames - limit) * 2u;
            out_frames = limit;
        }
        if (pcm_.size() + out_frames > limit) pcm_.drop_oldest(pcm_.size() + out_frames - limit);
    }
    return pcm_.push(out, out_frames);
}

void ServiceEngine::handle_status_change(const WHBT_STATUS& st) {
    const UINT16 prevSig = status_.signal_cid;
    const UINT16 prevMedia = status_.media_cid;
    status_ = st;

    if (!st.signal_cid && prevSig) {
        // Signaling dropped: tear down the session and wipe unread PCM.
        link_.disconnect();
        pcm_.clear();
        resampler_.reset();
        pacer_.stop();
        signal_connected_ = false;
        media_requested_driver_ = 0;
        media_connected_ = false;
        in_flight_ = false;
        idle_suspended_ = false;
        has_silence_since_ = false;
        pending_renegotiate_ = false;
        last_bitrate_kbps_ = 0;
        return;
    }

    if (st.signal_cid && !signal_connected_) {
        const a2dp::Channel sig{AVDTP_PSM, st.signal_cid, st.signal_cid, st.signal_mtu};
        signal_connected_ = link_.connect(sig, initiate_);
    }

    if (st.media_cid && !media_connected_) {
        // A BRB may complete after the AVDTP request timed out or was superseded.
        const auto request = link_.media_request();
        const a2dp::Channel media{AVDTP_PSM, st.media_cid, st.media_cid, st.media_mtu};
        media_connected_ = request && (!media_requested_driver_ || media_requested_driver_ == request) &&
            link_.attach_media(request, media, link_.initiate_media());
        media_requested_driver_ = 0;
        if (!media_connected_ && driver_) {
            (void)driver_->close_media(status_.session, st.media_cid);
        } else if (media_connected_) {
            apply_profile_capacity(link_.session().config().sample_rate);
            resampler_.reset();
            if (config_.enable_realtime_pacing) {
                pacer_.start(link_.session().config().sample_rate, now_());
            }
        }
    } else if (!st.media_cid && prevMedia) {
        media_connected_ = false;
        media_requested_driver_ = 0;
        in_flight_ = false;
        pcm_.clear();
        resampler_.reset();
        pacer_.stop();
    }
}

void ServiceEngine::handle_media_abort() {
    if (link_.session().config().codec != A2DP_SEL_LDAC ||
        config_.fallback_abort_threshold == 0u ||
        !config_.codec.allow_ldac) {
        return;
    }
    ldac_healthy_packets_ = 0;
    ++ldac_consecutive_aborts_;
    if (ldac_consecutive_aborts_ >= config_.fallback_abort_threshold &&
        link_.session().peer_capabilities().supports_sbc) {
        auto fallback_prefs = config_.codec;
        fallback_prefs.allow_ldac = false;
        link_.set_preferences(fallback_prefs);
        fallback_reason_pending_ = "LDAC link unstable; switched to SBC";
        pending_renegotiate_ = true;
    } else if (status_.signal_cid) {
        // Retry LDAC cleanly before falling back to SBC.
        pending_renegotiate_ = true;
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
        const uint32_t exact = link_.session().active_bitrate_kbps();
        if (exact > 0u) return exact;
        return cfg.sample_rate == 44100 ? 328u : 357u;
    }
    return 0;
}

bool ServiceEngine::preferences_differ_from_active() const {
    const auto active = link_.session().active_codec();
    if (active == A2DP_SEL_NONE) return false;
    if (active != snapshot_.requested_codec) return true;
    const auto& cfg = link_.session().config();
    if (active == A2DP_SEL_LDAC && config_.codec.ldac_pref_rate != 0u &&
        config_.codec.ldac_pref_rate != cfg.sample_rate) {
        // Only mark pending if peer actually supports the requested rate.
        const uint8_t req_bit = a2dp_ldac_rate_to_freq(config_.codec.ldac_pref_rate);
        if (req_bit && (link_.session().peer_capabilities().ldac_freq_mask & req_bit)) {
            return true;
        }
    }
    if (active == A2DP_SEL_SBC && config_.codec.sbc_pref_rate != 0u &&
        config_.codec.sbc_pref_rate != cfg.sample_rate) {
        const uint8_t req_bit = config_.codec.sbc_pref_rate == 44100u ? SBC_FREQ_44100 : SBC_FREQ_48000;
        if (link_.session().peer_capabilities().sbc_freq_mask & req_bit) {
            return true;
        }
    }
    return false;
}

void ServiceEngine::update_snapshot(const std::string& fallback_reason_hint) {
    snapshot_.session_id = status_.session;
    snapshot_.tx_stats = link_.session().tx_stats();
    snapshot_.pcm_underruns = pcm_underruns_;
    snapshot_.pcm_overruns = pcm_.overrun_frames();
    snapshot_.pacer_stall_clamps = pacer_.stall_clamps();
    snapshot_.peer_caps = link_.session().peer_capabilities();
    snapshot_.source_sample_rate = input_sample_rate_;
    snapshot_.source_format = input_format_;
    snapshot_.resampling_active = resampler_.is_resampling();
    snapshot_.idle_suspended = idle_suspended_;

    if (!driver_ || driver_->removed()) {
        snapshot_.state = ConnectionState::Disconnected;
        snapshot_.active_codec = A2DP_SEL_NONE;
        snapshot_.sample_rate = 0;
        snapshot_.target_bitrate_kbps = 0;
        snapshot_.active_ldac_eqmid = -1;
        snapshot_.active_sbc_bitpool = 0;
        snapshot_.active_sbc_channel_mode = 0;
        snapshot_.pending_renegotiation = false;
        snapshot_.resampling_active = false;
        snapshot_.idle_suspended = false;
        ++snapshot_.snapshot_seq;
        return;
    }

    const auto st = link_.session().state();
    const auto active = link_.session().active_codec();
    if (st == AVDTP_SRC_STREAMING) {
        snapshot_.state = ConnectionState::Streaming;
        snapshot_.sample_rate = link_.session().config().sample_rate;
    } else if (signal_connected_ && (st == AVDTP_SRC_IDLE || (st == AVDTP_SRC_OPEN && idle_suspended_))) {
        snapshot_.state = ConnectionState::ConnectedIdle;
        snapshot_.sample_rate = (st == AVDTP_SRC_OPEN) ? link_.session().config().sample_rate : 0u;
    } else if (signal_connected_ || status_.signal_cid) {
        snapshot_.state = ConnectionState::Negotiating;
        snapshot_.sample_rate = link_.session().config().sample_rate;
    } else {
        snapshot_.state = ConnectionState::Disconnected;
        snapshot_.sample_rate = 0;
    }

    snapshot_.active_codec = active;
    if (active != A2DP_SEL_NONE)
        snapshot_.abr_enabled = active == A2DP_SEL_LDAC && link_.session().negotiated_preferences().enable_abr;
    snapshot_.active_ldac_eqmid = link_.session().active_ldac_eqmid();
    snapshot_.active_sbc_bitpool = link_.session().active_sbc_bitpool();
    snapshot_.active_sbc_channel_mode = (active == A2DP_SEL_SBC) ? link_.session().config().sbc.cm : 0u;

    uint32_t bitrate = 0u;
    if (active != A2DP_SEL_NONE) {
        bitrate = (active == A2DP_SEL_SBC) ? link_.session().active_bitrate_kbps() : last_bitrate_kbps_;
        if (bitrate == 0u) bitrate = link_.session().active_bitrate_kbps();
    }
    snapshot_.target_bitrate_kbps = bitrate;
    if (active != A2DP_SEL_NONE && bitrate > 0u) {
        if (prev_bitrate_codec_ == active && prev_reported_bitrate_kbps_ > 0u &&
            bitrate != prev_reported_bitrate_kbps_) {
            ++snapshot_.bitrate_change_count;
        }
        prev_bitrate_codec_ = active;
        prev_reported_bitrate_kbps_ = bitrate;
    }

    if (!fallback_reason_hint.empty()) {
        snapshot_.fallback_reason = fallback_reason_hint;
    } else if (!fallback_reason_pending_.empty() && active == A2DP_SEL_SBC) {
        snapshot_.fallback_reason = fallback_reason_pending_;
    } else if (active == A2DP_SEL_SBC && snapshot_.requested_codec == A2DP_SEL_LDAC &&
               snapshot_.fallback_reason.empty()) {
        snapshot_.fallback_reason = "LDAC unavailable or rejected by sink";
    } else if (active == A2DP_SEL_LDAC) {
        snapshot_.fallback_reason.clear();
        fallback_reason_pending_.clear();
    }

    snapshot_.pending_renegotiation =
        pending_renegotiate_ ||
        (preferences_differ_from_active() && snapshot_.fallback_reason.empty());

    // Emit at most one notification per confirmed active codec switch on this session.
    if (active != A2DP_SEL_NONE) {
        if (last_confirmed_codec_ != A2DP_SEL_NONE && active != last_confirmed_codec_) {
            notifications_.push_back({
                status_.session, last_confirmed_codec_, active, snapshot_.fallback_reason
            });
        }
        last_confirmed_codec_ = active;
    }
    ++snapshot_.snapshot_seq;
}

a2dp::L2capLink::Time ServiceEngine::next_deadline() const {
    auto due = link_.next_deadline();
    if (config_.enable_realtime_pacing && pacer_.active() &&
        link_.session().state() == AVDTP_SRC_STREAMING) {
        const auto pacer_due = pacer_.next_due_time(128u);
        if (pacer_due < due) due = pacer_due;
    }
    if (config_.idle_suspend_ms > 0u && has_silence_since_ &&
        link_.session().state() == AVDTP_SRC_STREAMING) {
        const auto idle_due = silence_since_ + std::chrono::milliseconds(config_.idle_suspend_ms);
        if (idle_due < due) due = idle_due;
    }
    return due;
}

bool ServiceEngine::step() {
    if (!driver_) return false;
    if (driver_->removed()) {
        on_device_removed();
        return false;
    }

    const auto start_state = link_.session().state();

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
            const auto prev_state = link_.session().state();
            const bool ok = (mres == WhbtOk);
            (void)link_.complete(link_token, ok);
            if (ok && link_.session().active_codec() == A2DP_SEL_LDAC) {
                if (++ldac_healthy_packets_ >= 16u) {
                    ldac_consecutive_aborts_ = 0;
                }
            } else if (!ok && prev_state == AVDTP_SRC_STREAMING &&
                       link_.session().state() == AVDTP_SRC_ABORTING) {
                handle_media_abort();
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
    {
        const auto prev_state = link_.session().state();
        link_.dispatch();
        if (prev_state == AVDTP_SRC_STREAMING && link_.session().state() == AVDTP_SRC_ABORTING) {
            handle_media_abort();
        }
    }

    // 4b. React to a stream start or stop that the headset confirmed, refused, or requested.
    {
        const auto st = link_.session().state();
        if (st == AVDTP_SRC_STREAMING && start_state != AVDTP_SRC_STREAMING) {
            idle_suspended_ = false;
            pacer_.stop(); // Step 7 starts it again. The time before the start is not due audio.
            last_feed_ = {};
        } else if (st == AVDTP_SRC_OPEN &&
                   (start_state == AVDTP_SRC_STREAMING || start_state == AVDTP_SRC_STARTING)) {
            // Suspend from the headset, or a refused Start (for example, during a call).
            // Wait before the next Start so that this PC does not fight the headset.
            idle_suspended_ = true;
            has_silence_since_ = false;
            resume_after_ = now_() + std::chrono::seconds(1);
            pcm_.clear();
            pacer_.stop();
        }
    }

    // 5. Initiate outbound media channel open when AVDTP enters WAIT_MEDIA.
    if (status_.signal_cid && !status_.media_cid && !media_requested_driver_ &&
        link_.media_request() && link_.initiate_media() &&
        link_.session().state() == AVDTP_SRC_WAIT_MEDIA) {
        if (driver_->open_media(status_.session) == WhbtOk) {
            media_requested_driver_ = link_.media_request();
        }
    }

    // 6. Close driver media channel if AVDTP left STREAMING/OPEN and dropped media_request.
    if (status_.media_cid && !link_.media_request() && media_connected_) {
        if (in_flight_) {
            (void)driver_->cancel_media(status_.session, status_.media_cid, in_flight_kernel_token_);
        }
        (void)driver_->close_media(status_.session, status_.media_cid);
        media_connected_ = false;
        media_requested_driver_ = 0;
        pacer_.stop();
    }

    // 6b. Trigger queued in-session renegotiation once stream is idle and old media channel is gone.
    if (pending_renegotiate_ && status_.signal_cid && !status_.media_cid && !media_connected_ &&
        (link_.session().state() == AVDTP_SRC_IDLE || link_.session().state() == AVDTP_SRC_FAILED)) {
        pending_renegotiate_ = false;
        (void)link_.renegotiate();
    }

    // 7. Feed bounded PCM frames into encoder while streaming (paced or immediate).
    if (link_.session().state() == AVDTP_SRC_STREAMING) {
        const uint32_t rate = link_.session().config().sample_rate;
        if (config_.enable_realtime_pacing) {
            if (!pacer_.active() || pacer_.sample_rate() != rate) {
                pacer_.start(rate, now_());
            }
            const size_t ready = pcm_.size();
            const size_t due = ready ? pacer_.due_frames(now_()) : 0u;
            // Send the part above 3/4 of the target early. A source clock that is
            // faster than this clock then never fills the buffer.
            const size_t high = pcm_target_ / 4u * 3u;
            const size_t extra = ready > due + high ? ready - due - high : 0u;
            if (due + extra >= 128u) {
                const size_t chunk = (std::min)(due + extra, ready);
                std::vector<float> temp(chunk * 2u);
                const size_t got = pcm_.pop(temp.data(), chunk);
                if (got > 0u) {
                    // A longer gap is a pause in the source: loopback gives no data during silence.
                    const auto gap = now_() - last_feed_;
                    if (last_feed_ != a2dp::L2capLink::Time{} && gap > std::chrono::milliseconds(40) &&
                        gap < std::chrono::milliseconds(500)) {
                        ++pcm_underruns_;
                    }
                    last_feed_ = now_();
                    apply_fade_in(temp.data(), got);
                    pacer_.consume((std::min)(due, got));
                    const auto prev_st = link_.session().state();
                    (void)link_.write_f32(temp.data(), got, rate);
                    if (prev_st == AVDTP_SRC_STREAMING &&
                        link_.session().state() == AVDTP_SRC_ABORTING) {
                        handle_media_abort();
                    }
                }
            } else if (!ready && config_.idle_suspend_ms > 0u) {
                if (!has_silence_since_) {
                    has_silence_since_ = true;
                    silence_since_ = now_();
                }
            }
            if (config_.idle_suspend_ms > 0u && has_silence_since_ &&
                now_() - silence_since_ >= std::chrono::milliseconds(config_.idle_suspend_ms)) {
                idle_suspended_ = true;
                has_silence_since_ = false;
                pcm_.clear();
                pacer_.stop();
                (void)link_.suspend();
            }
        } else if (pcm_.size() > 0u) {
            const size_t chunk = (std::min)(pcm_.size(), size_t{960});
            std::vector<float> temp(chunk * 2u);
            const size_t got = pcm_.pop(temp.data(), chunk);
            if (got > 0u) {
                apply_fade_in(temp.data(), got);
                const auto prev_st = link_.session().state();
                (void)link_.write_f32(temp.data(), got, rate);
                if (prev_st == AVDTP_SRC_STREAMING &&
                    link_.session().state() == AVDTP_SRC_ABORTING) {
                    handle_media_abort();
                }
            }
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
                const auto prev_state = link_.session().state();
                (void)link_.complete(tx.token, false);
                if (prev_state == AVDTP_SRC_STREAMING &&
                    link_.session().state() == AVDTP_SRC_ABORTING) {
                    handle_media_abort();
                }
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
    resampler_.reset();
    pacer_.stop();
    has_silence_since_ = false;
    const bool ok = link_.suspend();
    update_snapshot();
    return ok;
}

bool ServiceEngine::resume() {
    if (!driver_) return false;
    idle_suspended_ = false;
    has_silence_since_ = false;
    const bool ok = link_.resume();
    if (ok && link_.session().config().sample_rate) {
        arm_resume_fade(link_.session().config().sample_rate);
        if (config_.enable_realtime_pacing) {
            pacer_.start(link_.session().config().sample_rate, now_());
        }
    }
    update_snapshot();
    return ok;
}

bool ServiceEngine::close() {
    if (!driver_) return false;
    pacer_.stop();
    has_silence_since_ = false;
    // Drain any buffered PCM into the encoder before issuing AVDTP Close.
    while (link_.session().state() == AVDTP_SRC_STREAMING && pcm_.size() > 0) {
        const size_t chunk = (std::min)(pcm_.size(), size_t{960});
        std::vector<float> temp(chunk * 2u);
        const size_t got = pcm_.pop(temp.data(), chunk);
        if (!got || !link_.write_f32(temp.data(), got, link_.session().config().sample_rate)) break;
    }
    resampler_.reset();
    const bool ok = link_.close();
    update_snapshot();
    return ok;
}

void ServiceEngine::on_device_removed() {
    link_.disconnect();
    pcm_.clear();
    resampler_.reset();
    pacer_.stop();
    signal_connected_ = false;
    media_requested_driver_ = 0;
    media_connected_ = false;
    in_flight_ = false;
    pending_renegotiate_ = false;
    idle_suspended_ = false;
    has_silence_since_ = false;
    ldac_consecutive_aborts_ = 0;
    ldac_healthy_packets_ = 0;
    fallback_reason_pending_.clear();
    in_flight_kernel_token_ = 0;
    in_flight_link_token_ = 0;
    last_bitrate_kbps_ = 0;
    prev_reported_bitrate_kbps_ = 0;
    prev_bitrate_codec_ = A2DP_SEL_NONE;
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

#include "offline_driver.h"

#include <cstring>
#include <utility>

namespace whbt {

Buffer request(UINT64 session, UINT16 cid, UINT64 token, const Buffer& data) {
    if (data.size() > WHBT_MAX_MEDIA) return {};
    const WHBT_REQUEST header{
        WHBT_VERSION, 0, static_cast<UINT32>(sizeof(WHBT_REQUEST) + data.size()),
        session, token, data.empty() ? 0u : static_cast<UINT32>(sizeof(WHBT_REQUEST)),
        static_cast<UINT16>(data.size()), cid
    };
    Buffer bytes(header.size);
    std::memcpy(bytes.data(), &header, sizeof(header));
    if (!data.empty()) std::memcpy(bytes.data() + sizeof(header), data.data(), data.size());
    return bytes;
}

bool decode_status(const Buffer& buffer, size_t returned, WHBT_STATUS& status) {
    WHBT_STATUS value{};
    if (returned != sizeof(value) || buffer.size() < returned) return false;
    std::memcpy(&value, buffer.data(), sizeof(value));
    if (value.version != WHBT_VERSION || value.reserved || value.size != returned ||
        !value.session) return false;
    if (!value.signal_cid) {
        if (value.signal_mtu || value.media_cid) return false;
    } else if (value.signal_cid < 0x40 || value.signal_mtu < 48 ||
               value.signal_cid == value.media_cid) {
        return false;
    }
    if (value.media_cid == 0) {
        if (value.media_mtu || value.pending_token) return false;
    } else if (value.media_cid < 0x40 || value.media_mtu < 48) {
        return false;
    }
    status = value;
    return true;
}

OfflineDriver::OfflineDriver(WHBT_BINDING binding)
    : binding_(binding), port_(CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1)) {}

OfflineDriver::~OfflineDriver() {
    if (port_) CloseHandle(port_);
}

Reply OfflineDriver::ioctl(UINT64 file, UINT32 access, UINT32 code, Buffer& buffer,
                           size_t input, size_t output) {
    if (!port_) return {WhbtFailed};
    if (input > buffer.size() || output > buffer.size()) return {WhbtBadSize};
    WHBT_REQUEST h{};
    const auto result = WhbtValidate(&binding_, file, access, code, buffer.data(), input, output, &h);
    if (result != WhbtOk) return {result};

    switch (code) {
    case WHBT_QUERY: {
        const WHBT_STATUS status{
            WHBT_VERSION, 0, sizeof(WHBT_STATUS), binding_.session, media_.empty() ? 0 : last_token_,
            binding_.signal_cid, binding_.signal_mtu, binding_.media_cid, binding_.media_mtu
        };
        std::memcpy(buffer.data(), &status, sizeof(status));
        return {WhbtOk, sizeof(status)};
    }
    case WHBT_READ_SIGNAL: {
        if (incoming_.empty()) return {WhbtEmpty};
        const auto size = incoming_.front().size();
        if (size > output) return {WhbtBadSize};
        std::memcpy(buffer.data(), incoming_.front().data(), size);
        incoming_.pop_front();
        return {WhbtOk, size};
    }
    case WHBT_SEND_SIGNAL:
        if (outgoing_.size() >= 16) return {WhbtBusy};
        outgoing_.emplace_back(buffer.data() + h.offset, buffer.data() + input);
        return {WhbtOk};
    case WHBT_SEND_MEDIA:
        if (!media_.empty()) return {WhbtBusy};
        if (h.token <= last_token_) return {WhbtStale};
        media_.assign(buffer.data() + h.offset, buffer.data() + input);
        last_token_ = h.token;
        return {WhbtPending};
    case WHBT_CANCEL:
        if (media_.empty() || h.token != last_token_ || posted_ || cancelled_) return {WhbtStale};
        cancelled_ = true;
        return {WhbtOk};
    case WHBT_OPEN_SIGNAL:
        if (binding_.signal_cid || open_signal_req_) return {WhbtBusy};
        open_signal_req_ = true;
        return {WhbtOk};
    case WHBT_CLOSE_SIGNAL:
        close_signal_channel();
        return {WhbtOk};
    case WHBT_OPEN_MEDIA:
        if (binding_.media_cid || open_media_req_) return {WhbtBusy};
        open_media_req_ = true;
        return {WhbtOk};
    case WHBT_CLOSE_MEDIA:
        close_media_channel();
        return {WhbtOk};
    case WHBT_WAIT_EVENT: {
        if (!event_dirty_) return {WhbtEmpty};
        event_dirty_ = false;
        const WHBT_STATUS status{
            WHBT_VERSION, 0, sizeof(WHBT_STATUS), binding_.session, media_.empty() ? 0 : last_token_,
            binding_.signal_cid, binding_.signal_mtu, binding_.media_cid, binding_.media_mtu
        };
        std::memcpy(buffer.data(), &status, sizeof(status));
        return {WhbtOk, sizeof(status)};
    }
    default:
        return {WhbtUnknownCode};
    }
}

bool OfflineDriver::open_signal_channel(UINT16 cid, UINT16 mtu) {
    if (!binding_.owner_file || binding_.signal_cid || cid < 0x40 || mtu < 48 ||
        cid == binding_.media_cid) return false;
    binding_.signal_cid = cid;
    binding_.signal_mtu = mtu > WHBT_MAX_SIGNAL ? static_cast<UINT16>(WHBT_MAX_SIGNAL) : mtu;
    open_signal_req_ = false;
    event_dirty_ = true;
    return true;
}

bool OfflineDriver::open_media_channel(UINT16 cid, UINT16 mtu) {
    if (!binding_.owner_file || !binding_.signal_cid || binding_.media_cid ||
        cid < 0x40 || mtu < 48 || cid == binding_.signal_cid) return false;
    binding_.media_cid = cid;
    binding_.media_mtu = mtu > WHBT_MAX_MEDIA ? static_cast<UINT16>(WHBT_MAX_MEDIA) : mtu;
    binding_.streaming = 1;
    open_media_req_ = false;
    event_dirty_ = true;
    return true;
}

void OfflineDriver::close_media_channel() {
    set_streaming(false);
    open_media_req_ = false;
    if (binding_.media_cid || binding_.media_mtu) {
        binding_.media_cid = 0;
        binding_.media_mtu = 0;
        event_dirty_ = true;
    }
}

void OfflineDriver::close_signal_channel() {
    close_media_channel();
    open_signal_req_ = false;
    incoming_.clear();
    outgoing_.clear();
    if (binding_.signal_cid || binding_.signal_mtu) {
        binding_.signal_cid = 0;
        binding_.signal_mtu = 0;
        event_dirty_ = true;
    }
}

bool OfflineDriver::consume_open_signal_request() {
    if (!open_signal_req_) return false;
    open_signal_req_ = false;
    return true;
}

bool OfflineDriver::consume_open_media_request() {
    if (!open_media_req_) return false;
    open_media_req_ = false;
    return true;
}

bool OfflineDriver::receive_signal(const UINT8* data, size_t size) {
    if (!binding_.owner_file || !data || size < 2 || size > WHBT_MAX_SIGNAL || incoming_.size() >= 16)
        return false;
    incoming_.emplace_back(data, data + size);
    return true;
}

bool OfflineDriver::take_signal(Buffer& packet) {
    if (outgoing_.empty()) return false;
    packet = std::move(outgoing_.front());
    outgoing_.pop_front();
    return true;
}

bool OfflineDriver::post(UINT64 session, UINT64 token, bool success) {
    if (session != binding_.session || token != last_token_ || media_.empty() || posted_) return false;
    const auto result = cancelled_ ? WhbtCancelled : (success ? WhbtOk : WhbtFailed);
    // The key identifies this port's only pending operation, even on 32-bit builds.
    posted_ = PostQueuedCompletionStatus(port_, static_cast<DWORD>(result), 1, nullptr) != FALSE;
    return posted_;
}

WHBT_RESULT OfflineDriver::poll(UINT64& token) {
    token = 0;
    if (!port_) return WhbtFailed;
    DWORD result = 0;
    ULONG_PTR key = 0;
    OVERLAPPED* operation = nullptr;
    if (!GetQueuedCompletionStatus(port_, &result, &key, &operation, 0))
        return GetLastError() == WAIT_TIMEOUT ? WhbtEmpty : WhbtFailed;
    if (key != 1 || operation || !posted_) return WhbtFailed;
    token = last_token_;
    posted_ = cancelled_ = false;
    media_.clear();
    return static_cast<WHBT_RESULT>(result);
}

void OfflineDriver::set_streaming(bool active) {
    binding_.streaming = active ? 1 : 0;
    if (!active && !media_.empty() && !posted_) cancelled_ = true;
}

void OfflineDriver::shutdown() {
    set_streaming(false);
    binding_.owner_file = 0;
    incoming_.clear();
    outgoing_.clear();
}

} // namespace whbt

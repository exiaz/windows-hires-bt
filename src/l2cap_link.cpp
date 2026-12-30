#include "l2cap_link.h"

#include <algorithm>
#include <utility>

namespace a2dp {
namespace {

bool valid(Channel c) {
    return c.psm == AVDTP_PSM && c.local >= 0x40 && c.remote >= 0x40 && c.tx_mtu >= 48;
}

bool command(const Sdu& packet) {
    return (packet.bytes.front() & 3) == AVDTP_MSG_COMMAND;
}

} // namespace

L2capLink::L2capLink(bool abr, std::function<Time()> clock)
    : now_(clock ? std::move(clock) : Clock::now), session_(*this, abr) {}

L2capLink::L2capLink(const CodecPreferences& prefs, std::function<Time()> clock)
    : now_(clock ? std::move(clock) : Clock::now), session_(*this, prefs) {}

bool L2capLink::connect(Channel signal, bool initiate) {
    if (signal_.local || !valid(signal)) return false;
    signal_ = signal;
    if (!initiate || session_.connect()) return true;
    disconnect();
    return false;
}

bool L2capLink::renegotiate() {
    dispatch();
    if (!signal_.local) return false;
    if (session_.state() != AVDTP_SRC_IDLE && session_.state() != AVDTP_SRC_FAILED) return false;
    return session_.connect();
}

void L2capLink::set_preferences(const CodecPreferences& prefs) {
    session_.set_preferences(prefs);
}

bool L2capLink::set_ldac_quality(ldac::Quality quality) {
    dispatch();
    return session_.set_ldac_quality(quality);
}

void L2capLink::disconnect() {
    session_.disconnected();
    signal_ = {};
    signals_.clear();
    signal_due_ = media_due_ = tick_due_ = Time::max();
}

bool L2capLink::send_signal(const uint8_t* data, size_t size) {
    if (!size || size > signal_.tx_mtu || signals_.size() >= 16) return false;
    signals_.push_back({signal_.remote, 0, {data, data + size}});
    // Peer requests and delay reports must not extend a command's deadline.
    if (command(signals_.back())) signal_due_ = now_() + signal_timeout;
    return true;
}

bool L2capLink::receive(uint16_t local, const uint8_t* data, size_t size) {
    if (!local || local != signal_.local || !data || !size || size > AVDTP_SIG_MTU_DEFAULT)
        return false;
    dispatch();
    const bool ready = session_.abr_ready();
    if (!session_.on_signal(data, size)) {
        disconnect();
        return false;
    }
    // A peer Abort or Close can supersede a command before it leaves the queue.
    if (!session_.signal_pending()) discard_commands();
    if (!ready && session_.abr_ready()) tick_due_ = now_() + interval;
    return true;
}

void L2capLink::discard_commands() {
    signals_.erase(std::remove_if(signals_.begin(), signals_.end(), command), signals_.end());
}

bool L2capLink::take(Sdu& packet) {
    dispatch();
    if (!signals_.empty()) {
        packet = std::move(signals_.front());
        signals_.pop_front();
        return true;
    }
    if (!outgoing_.token) return false;
    packet = std::move(outgoing_);
    outgoing_ = {};
    return true;
}

void L2capLink::open_media(uint64_t request, bool initiate) {
    media_request_ = request;
    initiate_media_ = initiate;
    signal_due_ = now_() + signal_timeout;
}

void L2capLink::close_media(uint64_t request) {
    if (media_request_ != request) return;
    media_request_ = 0;
    initiate_media_ = false;
    media_ = {};
}

bool L2capLink::attach_media(uint64_t request, Channel media, bool initiate) {
    dispatch();
    if (!request || request != media_request_ || media_.local || initiate != initiate_media_ ||
        !valid(media) || media.local == signal_.local || media.remote == signal_.remote ||
        session_.state() != AVDTP_SRC_WAIT_MEDIA) return false;
    media_ = media;
    return session_.media_connected(request, media.tx_mtu);
}

SendResult L2capLink::submit_media(uint64_t token, const uint8_t* data, size_t size) {
    if (!media_.remote || pending_ || !size || size > media_.tx_mtu) return SendResult::Failed;
    outgoing_ = {media_.remote, token, {data, data + size}};
    pending_ = token;
    media_due_ = now_() + media_timeout;
    return SendResult::Pending;
}

void L2capLink::cancel_media(uint64_t token) {
    if (token != pending_) return;
    outgoing_ = {};
    pending_ = 0;
    media_due_ = Time::max();
}

bool L2capLink::complete(uint64_t token, bool success) {
    dispatch();
    if (!token || token != pending_ || outgoing_.token) return false;
    pending_ = 0;
    media_due_ = Time::max();
    return session_.media_completed(token, success);
}

bool L2capLink::write(const int16_t* pcm, size_t frames, uint32_t rate) {
    dispatch();
    return session_.write(pcm, frames, rate);
}

bool L2capLink::write_f32(const float* stereo_pcm, size_t frames, uint32_t rate) {
    dispatch();
    return session_.write_f32(stereo_pcm, frames, rate);
}

bool L2capLink::suspend() { dispatch(); return session_.suspend(); }
bool L2capLink::resume() { dispatch(); return session_.resume(); }
bool L2capLink::close() { dispatch(); return session_.close(); }

L2capLink::Time L2capLink::next_deadline() const {
    auto due = media_due_;
    if (session_.signal_pending() || session_.state() == AVDTP_SRC_WAIT_MEDIA)
        due = std::min(due, signal_due_);
    if (session_.abr_ready()) due = std::min(due, tick_due_);
    return due;
}

void L2capLink::dispatch() {
    const auto now = now_();
    if (now >= signal_due_ &&
        (session_.signal_pending() || session_.state() == AVDTP_SRC_WAIT_MEDIA)) {
        discard_commands();
        session_.timeout();
    }
    if (pending_ && now >= media_due_) session_.media_timeout(pending_);
    if (session_.abr_ready() && now >= tick_due_) {
        // Preserve phase without inventing observations after a delayed wake.
        tick_due_ += interval * (1 + (now - tick_due_) / interval);
        if (session_.abr_tick()) ++ticks_;
    }
}

} // namespace a2dp

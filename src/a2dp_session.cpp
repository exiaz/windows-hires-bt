#include "a2dp_session.h"

#include <algorithm>

namespace a2dp {
namespace {

CodecPreferences make_default_prefs(bool enable_abr) {
    CodecPreferences p{};
    p.enable_abr = enable_abr;
    return p;
}

uint8_t sbc_blocks_from_bit(uint8_t bit) noexcept {
    switch (bit) {
        case SBC_BLOCK_4: return 4u;
        case SBC_BLOCK_8: return 8u;
        case SBC_BLOCK_12: return 12u;
        case SBC_BLOCK_16: return 16u;
        default: return 0u;
    }
}

uint8_t sbc_subbands_from_bit(uint8_t bit) noexcept {
    switch (bit) {
        case SBC_SUBBANDS_4: return 4u;
        case SBC_SUBBANDS_8: return 8u;
        default: return 0u;
    }
}

bool sbc_channel_mode_from_bit(uint8_t bit, sbc::ChannelMode& out) noexcept {
    switch (bit) {
        case SBC_CM_JOINT: out = sbc::ChannelMode::JointStereo; return true;
        case SBC_CM_STEREO: out = sbc::ChannelMode::Stereo; return true;
        case SBC_CM_DUAL: out = sbc::ChannelMode::DualChannel; return true;
        default: return false;
    }
}

bool sbc_alloc_from_bit(uint8_t bit, sbc::AllocationMethod& out) noexcept {
    switch (bit) {
        case SBC_ALLOC_LOUDNESS: out = sbc::AllocationMethod::Loudness; return true;
        case SBC_ALLOC_SNR: out = sbc::AllocationMethod::Snr; return true;
        default: return false;
    }
}

bool ldac_channel_mode_from_bit(uint8_t bit, ldac::ChannelMode& out) noexcept {
    switch (bit) {
        case LDAC_CM_STEREO: out = ldac::ChannelMode::Stereo; return true;
        case LDAC_CM_DUAL: out = ldac::ChannelMode::DualChannel; return true;
        case LDAC_CM_MONO: out = ldac::ChannelMode::Mono; return true;
        default: return false;
    }
}

} // namespace

Session::Session(Transport& transport, bool enable_abr)
    : Session(transport, make_default_prefs(enable_abr)) {}

Session::Session(Transport& transport, const CodecPreferences& prefs)
    : transport_(transport), prefs_(prefs) {
    init_source();
}

void Session::init_source() {
    static const avdtp_src_ops ops = {
        [](void* ctx, const uint8_t* data, size_t size) {
            auto& s = *static_cast<Session*>(ctx);
            if (!s.signal_failed_ && s.transport_.send_signal(data, size)) return 0;
            s.signal_failed_ = true;
            return -1;
        },
        [](void* ctx, int initiate) {
            auto& s = *static_cast<Session*>(ctx);
            if (s.signal_failed_) return;
            s.request_ = ++s.next_request_;
            s.transport_.open_media(s.request_, initiate != 0);
        },
        [](void* ctx) { static_cast<Session*>(ctx)->release_media(); },
        [](void* ctx, avdtp_src_state state) {
            auto& s = *static_cast<Session*>(ctx);
            if (state != AVDTP_SRC_STREAMING) {
                s.cancel_tx();
                if (state == AVDTP_SRC_OPEN) s.reset_encoder_for_resume();
            }
            // A peer Close can supersede an outstanding local command.
            if (state == AVDTP_SRC_IDLE) s.source_.pend_active = 0;
            if (state == AVDTP_SRC_CONFIGURING || state == AVDTP_SRC_CONFIGURED) {
                s.refresh_peer_caps();
            }
        },
        [](void* ctx, const a2dp_config*) {
            static_cast<Session*>(ctx)->refresh_peer_caps();
        },
        [](void* ctx, uint16_t delay_100us) {
            auto& s = *static_cast<Session*>(ctx);
            s.peer_caps_.supports_delay_reporting = true;
            s.peer_caps_.delay_100us = delay_100us;
        }
    };
    a2dp_prefs p{};
    a2dp_prefs_default(&p);
    p.allow_ldac = prefs_.allow_ldac ? 1u : 0u;
    p.ldac_freq_mask = static_cast<uint8_t>(
        prefs_.ldac_freq_mask & (LDAC_FREQ_44100 | LDAC_FREQ_48000 | LDAC_FREQ_88200 | LDAC_FREQ_96000));
    p.ldac_cm_mask = static_cast<uint8_t>(prefs_.ldac_cm_mask & (LDAC_CM_STEREO | LDAC_CM_DUAL));
    if (p.ldac_cm_mask == 0u) p.ldac_cm_mask = LDAC_CM_STEREO;
    p.ldac_pref_rate = prefs_.ldac_pref_rate;
    p.sbc_pref_rate = prefs_.sbc_pref_rate;
    avdtp_src_init(&source_, &ops, this, &p);

    // Both the initiator and acceptor must advertise the exact encoder capabilities.
    uint8_t sbc_cm = static_cast<uint8_t>(prefs_.sbc_cm_mask & (SBC_CM_JOINT | SBC_CM_STEREO | SBC_CM_DUAL));
    if (sbc_cm == 0u) sbc_cm = SBC_CM_JOINT | SBC_CM_STEREO;
    uint8_t sbc_blk = static_cast<uint8_t>(
        prefs_.sbc_block_mask & (SBC_BLOCK_4 | SBC_BLOCK_8 | SBC_BLOCK_12 | SBC_BLOCK_16));
    if (sbc_blk == 0u) sbc_blk = SBC_BLOCK_16;
    uint8_t sbc_sub = static_cast<uint8_t>(prefs_.sbc_subbands_mask & (SBC_SUBBANDS_4 | SBC_SUBBANDS_8));
    if (sbc_sub == 0u) sbc_sub = SBC_SUBBANDS_8;
    uint8_t sbc_alloc = static_cast<uint8_t>(prefs_.sbc_alloc_mask & (SBC_ALLOC_LOUDNESS | SBC_ALLOC_SNR));
    if (sbc_alloc == 0u) sbc_alloc = SBC_ALLOC_LOUDNESS;
    const uint8_t sbc_max_bp = std::clamp<uint8_t>(prefs_.sbc_max_bitpool, sbc::kMinBitpool, sbc::kMaxBitpool);

    const a2dp_sbc supported = {
        SBC_FREQ_44100 | SBC_FREQ_48000, sbc_cm,
        sbc_blk, sbc_sub, sbc_alloc, sbc::kMinBitpool, sbc_max_bp
    };
    for (size_t i = 0; i < source_.n_local; ++i) {
        auto& caps = source_.local[i].caps;
        if (caps.codec_type == A2DP_CODEC_SBC)
            caps.codec_info_len = static_cast<uint8_t>(
                a2dp_sbc_build(&supported, caps.codec_info, sizeof(caps.codec_info)));
    }
    negotiated_prefs_ = prefs_;
    prefs_dirty_ = false;
}

void Session::set_preferences(const CodecPreferences& prefs) {
    prefs_ = prefs;
    if (state() == AVDTP_SRC_IDLE || state() == AVDTP_SRC_FAILED) {
        const auto saved_caps = peer_caps_;
        init_source();
        peer_caps_ = saved_caps;
    } else {
        prefs_dirty_ = true;
    }
}

void Session::refresh_peer_caps() {
    if (source_.n_remote == 0u) {
        // Acceptor role: capture configured codec and delay reporting even without local DISCOVER.
        if (source_.config.codec == A2DP_SEL_LDAC) {
            peer_caps_.discovered = true;
            peer_caps_.supports_ldac = true;
            peer_caps_.ldac_freq_mask |= source_.config.ldac.freq;
            peer_caps_.ldac_cm_mask |= source_.config.ldac.cm;
        } else if (source_.config.codec == A2DP_SEL_SBC) {
            peer_caps_.discovered = true;
            peer_caps_.supports_sbc = true;
            peer_caps_.sbc_freq_mask |= source_.config.sbc.freq;
            peer_caps_.sbc_cm_mask |= source_.config.sbc.cm;
            peer_caps_.sbc_block_mask |= source_.config.sbc.block;
            peer_caps_.sbc_subbands_mask |= source_.config.sbc.subbands;
            peer_caps_.sbc_alloc_mask |= source_.config.sbc.alloc;
            peer_caps_.sbc_min_bitpool = source_.config.sbc.min_bitpool;
            peer_caps_.sbc_max_bitpool = source_.config.sbc.max_bitpool;
        }
        if (source_.peer_delay_reporting) peer_caps_.supports_delay_reporting = true;
        return;
    }

    const uint16_t prev_delay = peer_caps_.delay_100us;
    PeerCapabilities next{};
    next.discovered = true;
    next.delay_100us = prev_delay;
    for (size_t i = 0; i < source_.n_remote; ++i) {
        const auto& r = source_.remote[i];
        if (!r.caps_valid || !r.caps.has_codec) continue;
        if (r.caps.delay_reporting) next.supports_delay_reporting = true;
        a2dp_ldac ldac_c{};
        a2dp_sbc sbc_c{};
        if (a2dp_ldac_parse(r.caps.codec_type, r.caps.codec_info, r.caps.codec_info_len, &ldac_c) == 0) {
            next.supports_ldac = true;
            next.ldac_freq_mask |= ldac_c.freq;
            next.ldac_cm_mask |= ldac_c.cm;
        } else if (a2dp_sbc_parse(r.caps.codec_type, r.caps.codec_info, r.caps.codec_info_len, &sbc_c) == 0) {
            next.supports_sbc = true;
            next.sbc_freq_mask |= sbc_c.freq;
            next.sbc_cm_mask |= sbc_c.cm;
            next.sbc_block_mask |= sbc_c.block;
            next.sbc_subbands_mask |= sbc_c.subbands;
            next.sbc_alloc_mask |= sbc_c.alloc;
            next.sbc_min_bitpool = next.sbc_min_bitpool
                ? (std::min)(next.sbc_min_bitpool, sbc_c.min_bitpool)
                : sbc_c.min_bitpool;
            next.sbc_max_bitpool = (std::max)(next.sbc_max_bitpool, sbc_c.max_bitpool);
        } else if (r.caps.codec_type == 0x02u) {
            next.supports_aac = true;
        }
    }
    peer_caps_ = next;
}

Session::~Session() { release_media(); }

void Session::cancel_tx() {
    if (in_flight_) {
        transport_.cancel_media(in_flight_);
        ++tx_.cancelled;
        in_flight_ = 0;
    }
    tx_.dropped += waiting_.size();
    waiting_.clear();
    sent_media_ = false;
}

void Session::reset_encoder_for_resume() {
    if (ldac_ && ldac_->is_open()) {
        if (!ldac_->reset_for_resume()) {
            ldac_.reset();
        }
    }
    if (sbc_ && sbc_->is_open()) {
        if (!sbc_->reset_for_resume()) {
            sbc_.reset();
        }
    }
}

void Session::release_media() {
    cancel_tx();
    draining_ = false;
    ldac_.reset();
    sbc_.reset();
    active_sbc_bitpool_ = 0;
    if (request_) {
        transport_.close_media(request_);
        request_ = 0;
    }
}

void Session::disconnected() {
    avdtp_src_disconnected(&source_);
    release_media(); // The core skips media_close during Close and Abort.
    signal_failed_ = false;
    peer_caps_ = {};
    if (prefs_dirty_) init_source();
}

bool Session::check_signal(int result) {
    // Some protocol responses issue another command without returning its status.
    if (signal_failed_) {
        disconnected();
        return false;
    }
    return result == 0 && state() != AVDTP_SRC_FAILED;
}

bool Session::connect() {
    if (prefs_dirty_ && (state() == AVDTP_SRC_IDLE || state() == AVDTP_SRC_FAILED)) {
        const auto saved_caps = peer_caps_;
        init_source();
        peer_caps_ = saved_caps;
    }
    return check_signal(avdtp_src_connect(&source_));
}

bool Session::on_signal(const uint8_t* data, size_t size) {
    if (!data || !size || size > AVDTP_SIG_MTU_DEFAULT) return false;
    if (!check_signal(avdtp_src_on_signal(&source_, data, size))) return false;
    // A peer Suspend can interrupt the final drain after finish().
    if (draining_ && state() == AVDTP_SRC_OPEN) return close();
    return true;
}

bool Session::submit(const uint8_t* data, size_t size) {
    const auto token = ++next_token_;
    ++tx_.submitted;
    const auto result = transport_.submit_media(token, data, size);
    if (result == SendResult::Failed) {
        ++tx_.failed;
        return false;
    }
    if (result == SendResult::Pending) {
        in_flight_ = token;
    } else {
        ++tx_.completed;
        sent_media_ = true;
    }
    return true;
}

bool Session::enqueue(const uint8_t* data, size_t size) {
    if (!in_flight_) return submit(data, size);
    if (waiting_.size() >= kMaxPending - 1) {
        ++tx_.dropped;
        return false;
    }
    waiting_.emplace_back(data, data + size);
    return true;
}

bool Session::media_completed(uint64_t token, bool success) {
    if (!token || token != in_flight_) return false;
    in_flight_ = 0;
    if (!success) {
        ++tx_.failed;
        return abort_stream();
    }
    ++tx_.completed;
    sent_media_ = true;
    while (!in_flight_ && !waiting_.empty()) {
        const auto& packet = waiting_.front();
        const bool ok = submit(packet.data(), packet.size());
        waiting_.pop_front();
        if (!ok) return abort_stream();
    }
    if (draining_ && !in_flight_) return close();
    return true;
}

bool Session::media_timeout(uint64_t token) {
    if (!token || token != in_flight_) return false;
    abort_stream();
    return true;
}

bool Session::abr_ready() const {
    return negotiated_prefs_.enable_abr && ldac_ && !draining_ && state() == AVDTP_SRC_STREAMING;
}

bool Session::abr_tick() {
    if (!abr_ready()) return false;
    if (!ldac_->abr_tick(static_cast<unsigned>(queue_depth()))) return abort_stream();
    return true;
}

bool Session::set_ldac_quality(ldac::Quality quality) {
    prefs_.ldac_quality = quality;
    if (!ldac_ || negotiated_prefs_.enable_abr || draining_ || state() != AVDTP_SRC_STREAMING) {
        return false;
    }
    if (!ldac_->set_quality(quality)) return false;
    negotiated_prefs_.ldac_quality = quality;
    return true;
}

bool Session::open_encoder(size_t mtu) {
    auto send = [this](const uint8_t* data, size_t size) {
        return enqueue(data, size);
    };
    const auto& cfg = config();
    if (cfg.channels != 2) return false;
    if (cfg.codec == A2DP_SEL_LDAC) {
        ldac::ChannelMode cm = ldac::ChannelMode::Stereo;
        if (!ldac_channel_mode_from_bit(cfg.ldac.cm, cm) || cm == ldac::ChannelMode::Mono) {
            return false;
        }
        ldac::StreamConfig out;
        out.enable_abr = negotiated_prefs_.enable_abr;
        out.sample_rate = cfg.sample_rate;
        out.format = negotiated_prefs_.ldac_sample_format;
        out.channel_mode = cm;
        out.quality = negotiated_prefs_.ldac_quality;
        out.abr_max_quality = negotiated_prefs_.ldac_abr_max_quality;
        out.abr_thresholds = negotiated_prefs_.ldac_abr_thresholds;
        out.mtu = (std::min)(mtu, ldac::kMaxMtu);
        ldac_ = std::make_unique<ldac::LdacStream>();
        return ldac_->open(out, send);
    }
    if (cfg.codec != A2DP_SEL_SBC || cfg.sbc.min_bitpool > sbc::kMaxBitpool)
        return false;
    sbc::ChannelMode sbc_cm = sbc::ChannelMode::JointStereo;
    sbc::AllocationMethod sbc_alloc = sbc::AllocationMethod::Loudness;
    const uint8_t blocks = sbc_blocks_from_bit(cfg.sbc.block);
    const uint8_t subbands = sbc_subbands_from_bit(cfg.sbc.subbands);
    if (!sbc_channel_mode_from_bit(cfg.sbc.cm, sbc_cm) ||
        !sbc_alloc_from_bit(cfg.sbc.alloc, sbc_alloc) ||
        blocks == 0u || subbands == 0u) {
        return false;
    }
    const uint8_t max_allowed = std::clamp<uint8_t>(negotiated_prefs_.sbc_max_bitpool, sbc::kMinBitpool, sbc::kMaxBitpool);
    uint8_t chosen_bitpool = (std::min)(cfg.sbc.max_bitpool, max_allowed);
    if (chosen_bitpool < cfg.sbc.min_bitpool) chosen_bitpool = cfg.sbc.min_bitpool;
    if (chosen_bitpool > sbc::kMaxBitpool) return false;

    sbc::StreamConfig out;
    out.sample_rate = cfg.sample_rate;
    out.channel_mode = sbc_cm;
    out.blocks = blocks;
    out.subbands = subbands;
    out.allocation = sbc_alloc;
    out.bitpool = chosen_bitpool;
    out.max_frames_per_packet = negotiated_prefs_.sbc_max_frames_per_packet ? negotiated_prefs_.sbc_max_frames_per_packet : 15u;
    out.mtu = (std::min)(mtu, sbc::kMaxMtu);
    sbc_ = std::make_unique<sbc::SbcStream>();
    if (!sbc_->open(out, send)) return false;
    active_sbc_bitpool_ = chosen_bitpool;
    return true;
}

bool Session::abort_stream() {
    release_media();
    if (avdtp_src_abort(&source_) != 0 || signal_failed_) disconnected();
    return false;
}

bool Session::media_connected(uint64_t request, size_t mtu) {
    if (!request || request != request_ || state() != AVDTP_SRC_WAIT_MEDIA) return false;
    if (!open_encoder(mtu)) return abort_stream();
    avdtp_src_media_connected(&source_); // Auto-Start only after encoder initialization.
    return check_signal(0);
}

a2dp_codec_id Session::active_codec() const {
    return sent_media_ && state() == AVDTP_SRC_STREAMING ? config().codec : A2DP_SEL_NONE;
}

uint32_t Session::active_bitrate_kbps() const {
    if (active_codec() == A2DP_SEL_NONE) return 0u;
    if (ldac_) {
        const int br = ldac_->active_bitrate_kbps();
        return br > 0 ? static_cast<uint32_t>(br) : 0u;
    }
    if (sbc_) return sbc_->bitrate_kbps();
    return 0u;
}

int Session::active_ldac_eqmid() const {
    return ldac_ ? ldac_->active_eqmid() : -1;
}

uint8_t Session::active_sbc_bitpool() const {
    return sbc_ ? active_sbc_bitpool_ : 0u;
}

bool Session::write(const int16_t* pcm, size_t frames, uint32_t sample_rate) {
    if (state() != AVDTP_SRC_STREAMING || draining_ || sample_rate != config().sample_rate ||
        (!pcm && frames) || (!ldac_ && !sbc_)) return false;
    bool ok = false;
    if (ldac_) {
        if (ldac_->sample_format() == ldac::SampleFormat::S16LE) {
            ok = ldac_->write(pcm, frames);
        } else {
            // Promote S16LE to configured LDAC sample format without altering caller contract.
            std::vector<float> tmp(frames * 2u);
            whbt::convert_stereo_to_f32(pcm, whbt::PcmFormat::S16LE, frames, tmp.data());
            return write_f32(tmp.data(), frames, sample_rate);
        }
    } else {
        ok = sbc_->write(pcm, frames);
    }
    if (!ok) return abort_stream();
    return true;
}

bool Session::write_f32(const float* stereo_pcm, size_t frames, uint32_t sample_rate) {
    if (state() != AVDTP_SRC_STREAMING || draining_ || sample_rate != config().sample_rate ||
        (!stereo_pcm && frames) || (!ldac_ && !sbc_)) return false;
    if (frames == 0u) return true;
    bool ok = false;
    if (ldac_) {
        switch (ldac_->sample_format()) {
            case ldac::SampleFormat::F32LE:
                ok = ldac_->write(stereo_pcm, frames);
                break;
            case ldac::SampleFormat::S24LE: {
                pcm_scratch_.resize(frames * 6u);
                whbt::convert_f32_to_s24(stereo_pcm, frames, pcm_scratch_.data());
                ok = ldac_->write(pcm_scratch_.data(), frames);
                break;
            }
            case ldac::SampleFormat::S32LE: {
                pcm_scratch_.resize(frames * 8u);
                whbt::convert_f32_to_s32(stereo_pcm, frames, reinterpret_cast<int32_t*>(pcm_scratch_.data()));
                ok = ldac_->write(pcm_scratch_.data(), frames);
                break;
            }
            case ldac::SampleFormat::S16LE: {
                pcm_scratch_.resize(frames * 4u);
                whbt::convert_f32_to_s16(stereo_pcm, frames, reinterpret_cast<int16_t*>(pcm_scratch_.data()));
                ok = ldac_->write(pcm_scratch_.data(), frames);
                break;
            }
        }
    } else {
        pcm_scratch_.resize(frames * 4u);
        whbt::convert_f32_to_s16(stereo_pcm, frames, reinterpret_cast<int16_t*>(pcm_scratch_.data()));
        ok = sbc_->write(reinterpret_cast<const int16_t*>(pcm_scratch_.data()), frames);
    }
    if (!ok) return abort_stream();
    return true;
}

bool Session::suspend() { return !draining_ && check_signal(avdtp_src_suspend(&source_)); }
bool Session::resume() { return check_signal(avdtp_src_start(&source_)); }

bool Session::close() {
    if (!draining_ && state() == AVDTP_SRC_STREAMING && !source_.pend_active) {
        if (ldac_ && !ldac_->finish()) return abort_stream();
        if (sbc_ && !sbc_->finish()) return abort_stream();
        draining_ = in_flight_ != 0;
    }
    if (draining_ && in_flight_) return true;
    draining_ = false;
    return check_signal(avdtp_src_close(&source_));
}

void Session::timeout() {
    if (state() == AVDTP_SRC_WAIT_MEDIA) {
        abort_stream();
        return;
    }
    avdtp_src_timeout(&source_);
    // Cancel media immediately, but keep the Abort transaction until its
    // response or timeout. Do not let a late Start enable the previous stream.
    if (state() == AVDTP_SRC_ABORTING) release_media();
    if (signal_failed_) disconnected();
}

} // namespace a2dp

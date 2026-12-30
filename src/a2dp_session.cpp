#include "a2dp_session.h"

#include <algorithm>

namespace a2dp {

Session::Session(Transport& transport) : transport_(transport) {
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
            if (state != AVDTP_SRC_STREAMING) s.sent_media_ = false;
            // A peer Close can supersede an outstanding local command.
            if (state == AVDTP_SRC_IDLE) s.source_.pend_active = 0;
        },
        nullptr, nullptr
    };
    a2dp_prefs prefs{};
    a2dp_prefs_default(&prefs);
    prefs.ldac_cm_mask = LDAC_CM_STEREO;
    prefs.ldac_pref_rate = 48000;
    avdtp_src_init(&source_, &ops, this, &prefs);

    // Both the initiator and acceptor must use the same encoder capabilities.
    const a2dp_sbc supported = {
        SBC_FREQ_44100 | SBC_FREQ_48000, SBC_CM_STEREO | SBC_CM_JOINT,
        SBC_BLOCK_16, SBC_SUBBANDS_8, SBC_ALLOC_LOUDNESS, sbc::kMinBitpool, sbc::kMaxBitpool
    };
    for (size_t i = 0; i < source_.n_local; ++i) {
        auto& caps = source_.local[i].caps;
        if (caps.codec_type == A2DP_CODEC_SBC)
            caps.codec_info_len = static_cast<uint8_t>(
                a2dp_sbc_build(&supported, caps.codec_info, sizeof(caps.codec_info)));
    }
}

Session::~Session() { release_media(); }

void Session::release_media() {
    ldac_.reset();
    sbc_.reset();
    sent_media_ = false;
    if (request_) {
        transport_.close_media(request_);
        request_ = 0;
    }
}

void Session::disconnected() {
    avdtp_src_disconnected(&source_);
    release_media(); // The core skips media_close during Close and Abort.
    signal_failed_ = false;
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
    return check_signal(avdtp_src_connect(&source_));
}

bool Session::on_signal(const uint8_t* data, size_t size) {
    if (!data || !size || size > AVDTP_SIG_MTU_DEFAULT) return false;
    return check_signal(avdtp_src_on_signal(&source_, data, size));
}

bool Session::open_encoder(size_t mtu) {
    auto send = [this](const uint8_t* data, size_t size) {
        if (!transport_.send_media(data, size)) return false;
        sent_media_ = true;
        return true;
    };
    const auto& cfg = config();
    if (cfg.channels != 2) return false;
    if (cfg.codec == A2DP_SEL_LDAC && cfg.ldac.cm == LDAC_CM_STEREO) {
        ldac::StreamConfig out;
        out.sample_rate = cfg.sample_rate;
        out.mtu = std::min(mtu, ldac::kMaxMtu);
        ldac_ = std::make_unique<ldac::LdacStream>();
        return ldac_->open(out, send);
    }
    if (cfg.codec != A2DP_SEL_SBC || cfg.sbc.min_bitpool > sbc::kMaxBitpool)
        return false;
    sbc::StreamConfig out;
    out.sample_rate = cfg.sample_rate;
    out.channel_mode = cfg.sbc.cm == SBC_CM_JOINT ? sbc::ChannelMode::JointStereo : sbc::ChannelMode::Stereo;
    out.bitpool = std::min(cfg.sbc.max_bitpool, sbc::kMaxBitpool);
    out.mtu = std::min(mtu, sbc::kMaxMtu);
    sbc_ = std::make_unique<sbc::SbcStream>();
    return sbc_->open(out, send);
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

bool Session::write(const int16_t* pcm, size_t frames, uint32_t sample_rate) {
    if (state() != AVDTP_SRC_STREAMING || sample_rate != config().sample_rate ||
        (!pcm && frames) || (!ldac_ && !sbc_)) return false;
    const bool ok = ldac_ ? ldac_->write(pcm, frames) : sbc_->write(pcm, frames);
    if (!ok) return abort_stream();
    return true;
}

bool Session::suspend() { return check_signal(avdtp_src_suspend(&source_)); }
bool Session::resume() { return check_signal(avdtp_src_start(&source_)); }

bool Session::close() {
    if (state() == AVDTP_SRC_STREAMING && !source_.pend_active) {
        if (ldac_ && !ldac_->finish()) return abort_stream();
        if (sbc_ && !sbc_->finish()) return abort_stream();
    }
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

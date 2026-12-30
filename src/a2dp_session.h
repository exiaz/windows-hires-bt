#pragma once

#include "audio_pipeline.h"
#include "ldac_stream.h"
#include "sbc_stream.h"
#include "avdtp_source.h"

#include <deque>
#include <vector>

namespace a2dp {

struct CodecPreferences {
    bool allow_ldac = true;
    uint8_t ldac_freq_mask = LDAC_FREQ_44100 | LDAC_FREQ_48000 | LDAC_FREQ_88200 | LDAC_FREQ_96000;
    uint8_t ldac_cm_mask = LDAC_CM_STEREO;
    uint32_t ldac_pref_rate = 48000;
    ldac::Quality ldac_quality = ldac::Quality::Sq;
    ldac::Quality ldac_abr_max_quality = ldac::Quality::Hq;
    ldac::AbrThresholds ldac_abr_thresholds{};
    ldac::SampleFormat ldac_sample_format = ldac::SampleFormat::S16LE;
    bool enable_abr = false;

    uint32_t sbc_pref_rate = 48000;
    uint8_t sbc_cm_mask = SBC_CM_JOINT | SBC_CM_STEREO;
    uint8_t sbc_block_mask = SBC_BLOCK_4 | SBC_BLOCK_8 | SBC_BLOCK_12 | SBC_BLOCK_16;
    uint8_t sbc_subbands_mask = SBC_SUBBANDS_4 | SBC_SUBBANDS_8;
    uint8_t sbc_alloc_mask = SBC_ALLOC_LOUDNESS | SBC_ALLOC_SNR;
    uint8_t sbc_max_bitpool = sbc::kMaxBitpool;
    uint8_t sbc_max_frames_per_packet = 15;
};

struct PeerCapabilities {
    bool discovered = false;
    bool supports_ldac = false;
    uint8_t ldac_freq_mask = 0;
    uint8_t ldac_cm_mask = 0;
    bool supports_sbc = false;
    uint8_t sbc_freq_mask = 0;
    uint8_t sbc_cm_mask = 0;
    uint8_t sbc_block_mask = 0;
    uint8_t sbc_subbands_mask = 0;
    uint8_t sbc_alloc_mask = 0;
    uint8_t sbc_min_bitpool = 0;
    uint8_t sbc_max_bitpool = 0;
    bool supports_aac = false;
    bool supports_delay_reporting = false;
    uint16_t delay_100us = 0;
};

enum class SendResult { Complete, Pending, Failed };

struct TxStats {
    uint64_t submitted = 0; // Transport attempts, including immediate failures.
    uint64_t completed = 0;
    uint64_t failed = 0;
    uint64_t cancelled = 0; // Pending send invalidated by this session.
    uint64_t dropped = 0;   // Packets discarded before submission.
};

// Serialize all events. Transport calls must not re-enter the session.
// Copy outgoing packets before returning. False means the send failed.
struct Transport {
    virtual ~Transport() = default;
    virtual bool send_signal(const uint8_t* data, size_t size) = 0;
    virtual void open_media(uint64_t request, bool initiate) = 0;
    virtual void close_media(uint64_t request) = 0;
    virtual bool send_media(const uint8_t* data, size_t size) = 0;
    // Async transports override both methods. Keep a copy until I/O completes,
    // even after cancel. Route tokens only to the session that issued them.
    virtual SendResult submit_media(uint64_t, const uint8_t* data, size_t size) {
        return send_media(data, size) ? SendResult::Complete : SendResult::Failed;
    }
    virtual void cancel_media(uint64_t) {}
};

// One signaling link. The transport outlives the session and owns the timers.
// For incoming connections, deliver signaling directly without calling connect().
class Session {
public:
    static constexpr size_t kMaxPending = 32; // Includes the packet in flight.
    explicit Session(Transport& transport, bool enable_abr = false);
    Session(Transport& transport, const CodecPreferences& prefs);
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    void set_preferences(const CodecPreferences& prefs);
    const CodecPreferences& preferences() const { return prefs_; }
    const CodecPreferences& negotiated_preferences() const { return negotiated_prefs_; }
    const PeerCapabilities& peer_capabilities() const { return peer_caps_; }

    bool connect();
    bool on_signal(const uint8_t* data, size_t size);
    // Complete the matching open request. Use MTU 0 for a failed open.
    bool media_connected(uint64_t request, size_t mtu);
    // For Pending sends, report completion or expiry of the transport deadline.
    // Stale tokens return false without changing the current stream.
    bool media_completed(uint64_t token, bool success);
    bool media_timeout(uint64_t token);
    // The owner supplies a 20 ms clock. Do not replay missed ticks.
    bool abr_tick();
    bool abr_ready() const;
    bool set_ldac_quality(ldac::Quality quality);
    bool signal_pending() const { return source_.pend_active != 0; }
    size_t queue_depth() const { return waiting_.size(); }
    const TxStats& tx_stats() const { return tx_; } // Cumulative for this session.
    void timeout();
    void disconnected();

    // Interleaved stereo S16LE or F32LE at the negotiated sample rate.
    bool write(const int16_t* pcm, size_t frames, uint32_t sample_rate);
    bool write_f32(const float* stereo_pcm, size_t frames, uint32_t sample_rate);
    bool suspend();
    bool resume();
    bool close(); // Defers AVDTP Close until pending media drains.

    avdtp_src_state state() const { return source_.state; }
    const a2dp_config& config() const { return source_.config; }
    a2dp_codec_id active_codec() const;
    uint32_t active_bitrate_kbps() const;
    int active_ldac_eqmid() const;
    uint8_t active_sbc_bitpool() const;

private:
    void init_source();
    void refresh_peer_caps();
    void reset_encoder_for_resume();
    bool open_encoder(size_t mtu);
    bool enqueue(const uint8_t* data, size_t size);
    bool submit(const uint8_t* data, size_t size);
    void cancel_tx();
    void release_media();
    bool abort_stream();
    bool check_signal(int result);

    Transport& transport_;
    CodecPreferences prefs_{};
    CodecPreferences negotiated_prefs_{};
    bool prefs_dirty_ = false;
    PeerCapabilities peer_caps_{};
    TxStats tx_{};
    std::deque<std::vector<uint8_t>> waiting_;
    std::vector<uint8_t> pcm_scratch_;
    uint64_t next_token_ = 0;
    uint64_t in_flight_ = 0;
    bool draining_ = false;
    avdtp_source source_{};
    std::unique_ptr<ldac::LdacStream> ldac_;
    std::unique_ptr<sbc::SbcStream> sbc_;
    uint8_t active_sbc_bitpool_ = 0;
    uint64_t next_request_ = 0;
    uint64_t request_ = 0;
    bool sent_media_ = false;
    bool signal_failed_ = false;
};

} // namespace a2dp

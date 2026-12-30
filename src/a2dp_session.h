#pragma once

#include "ldac_stream.h"
#include "sbc_stream.h"
#include "avdtp_source.h"

namespace a2dp {

// Serialize all events. Transport calls must not re-enter the session.
// Copy outgoing packets before returning. False means the send failed.
struct Transport {
    virtual ~Transport() = default;
    virtual bool send_signal(const uint8_t* data, size_t size) = 0;
    virtual void open_media(uint64_t request, bool initiate) = 0;
    virtual void close_media(uint64_t request) = 0;
    virtual bool send_media(const uint8_t* data, size_t size) = 0;
};

// One signaling link. The transport outlives the session and owns the timers.
// For incoming connections, deliver signaling directly without calling connect().
class Session {
public:
    explicit Session(Transport& transport);
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    bool connect();
    bool on_signal(const uint8_t* data, size_t size);
    // Complete the matching open request. Use MTU 0 for a failed open.
    bool media_connected(uint64_t request, size_t mtu);
    void timeout();
    void disconnected();

    // Interleaved stereo S16LE. No resampling or queueing across links.
    bool write(const int16_t* pcm, size_t frames, uint32_t sample_rate);
    bool suspend();
    bool resume();
    bool close();

    avdtp_src_state state() const { return source_.state; }
    const a2dp_config& config() const { return source_.config; }
    a2dp_codec_id active_codec() const;

private:
    bool open_encoder(size_t mtu);
    void release_media();
    bool abort_stream();
    bool check_signal(int result);

    Transport& transport_;
    avdtp_source source_{};
    std::unique_ptr<ldac::LdacStream> ldac_;
    std::unique_ptr<sbc::SbcStream> sbc_;
    uint64_t next_request_ = 0;
    uint64_t request_ = 0;
    bool sent_media_ = false;
    bool signal_failed_ = false;
};

} // namespace a2dp

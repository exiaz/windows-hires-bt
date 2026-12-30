#pragma once

#include "a2dp_session.h"

#include <chrono>
#include <functional>

namespace a2dp {

// One serialized, offline AVDTP link. SDUs exclude the L2CAP and HCI headers.
// Receive on local CIDs and transmit to the peer's CIDs.
struct Channel {
    uint16_t psm;
    uint16_t local;
    uint16_t remote;
    uint16_t tx_mtu;
};

struct Sdu {
    uint16_t destination;
    uint64_t token; // Zero for signaling. Complete each media token once.
    std::vector<uint8_t> bytes;
};

class L2capLink final : private Transport {
public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    static constexpr auto signal_timeout = std::chrono::seconds(5);
    static constexpr auto media_timeout = std::chrono::milliseconds(250);
    static constexpr auto interval = std::chrono::milliseconds(ldac::kAbrIntervalMs);

    explicit L2capLink(bool abr = false, std::function<Time()> clock = Clock::now);
    explicit L2capLink(const CodecPreferences& prefs, std::function<Time()> clock = Clock::now);
    bool connect(Channel signal, bool initiate);
    bool renegotiate();
    void set_preferences(const CodecPreferences& prefs);
    bool set_ldac_quality(ldac::Quality quality);
    void disconnect();
    bool receive(uint16_t local, const uint8_t* data, size_t size);
    bool take(Sdu& packet);
    uint64_t media_request() const { return media_request_; }
    bool initiate_media() const { return initiate_media_; }
    bool attach_media(uint64_t request, Channel media, bool initiate);
    bool complete(uint64_t token, bool success);
    bool write(const int16_t* pcm, size_t frames, uint32_t rate);
    bool write_f32(const float* stereo_pcm, size_t frames, uint32_t rate);
    bool suspend();
    bool resume();
    bool close();
    const Session& session() const { return session_; }

    // Time::max() means idle. Dispatch on the owner thread, never in a callback.
    Time next_deadline() const;
    void dispatch();
    uint64_t abr_ticks() const { return ticks_; }

private:
    void discard_commands();
    bool send_signal(const uint8_t* data, size_t size) override;
    void open_media(uint64_t request, bool initiate) override;
    void close_media(uint64_t request) override;
    bool send_media(const uint8_t*, size_t) override { return false; } // Async only.
    SendResult submit_media(uint64_t token, const uint8_t* data, size_t size) override;
    void cancel_media(uint64_t token) override;

    std::function<Time()> now_;
    Channel signal_{}, media_{};
    uint64_t media_request_ = 0;
    bool initiate_media_ = false;
    std::deque<Sdu> signals_;
    Sdu outgoing_{};
    uint64_t pending_ = 0;
    Time signal_due_ = Time::max();
    Time media_due_ = Time::max();
    Time tick_due_ = Time::max();
    uint64_t ticks_ = 0;
    Session session_; // Destroy first so cancellation can still access the link.
};

} // namespace a2dp

#pragma once

#include "l2cap_link.h"
#include "offline_driver.h"

#include <cfgmgr32.h>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace whbt {

enum class ListeningProfile { HighQuality, LowLatency };

enum class ConnectionState {
    Disconnected,
    ConnectedIdle,
    Negotiating,
    Streaming,
    ServiceUnavailable
};

// Bounded stereo S16LE ring buffer between audio capture/render and encoder.
// Never reallocates on overrun; stale frames are wiped on disconnect/removal.
class PcmRingBuffer {
public:
    static constexpr size_t kHighQualityFrames = 1920; // 40 ms @ 48 kHz
    static constexpr size_t kLowLatencyFrames = 960;   // 20 ms @ 48 kHz

    explicit PcmRingBuffer(size_t capacity_frames = kHighQualityFrames);
    void set_capacity(size_t capacity_frames);
    size_t capacity() const { return capacity_; }
    size_t size() const { return count_; }
    size_t push(const int16_t* stereo_pcm, size_t frames);
    size_t pop(int16_t* stereo_out, size_t frames);
    void clear();

    uint64_t overrun_frames() const { return overrun_frames_; }
    uint64_t underrun_events() const { return underrun_events_; }

private:
    std::vector<int16_t> storage_;
    size_t capacity_ = 0;
    size_t head_ = 0;
    size_t count_ = 0;
    uint64_t overrun_frames_ = 0;
    uint64_t underrun_events_ = 0;
};

struct SessionSnapshot {
    uint64_t session_id = 0;
    uint64_t snapshot_seq = 0;
    ConnectionState state = ConnectionState::Disconnected;
    ListeningProfile profile = ListeningProfile::HighQuality;
    a2dp_codec_id requested_codec = A2DP_SEL_LDAC;
    a2dp_codec_id active_codec = A2DP_SEL_NONE;
    uint32_t sample_rate = 0;
    uint32_t target_bitrate_kbps = 0;
    bool abr_enabled = false;
    bool pending_renegotiation = false;
    std::string fallback_reason;
    a2dp::TxStats tx_stats{};
    uint64_t pcm_underruns = 0;
    uint64_t pcm_overruns = 0;
};

// Emitted at most once per confirmed active codec switch on a live session.
// Never emitted on initial connect, device switch, or LDAC ABR bitrate swings.
struct CodecNotification {
    uint64_t session_id = 0;
    a2dp_codec_id previous_codec = A2DP_SEL_NONE;
    a2dp_codec_id new_codec = A2DP_SEL_NONE;
    std::string reason;
};

// Transport abstraction over ABI v1 (implemented for OfflineDriver and Win32 device HANDLE).
struct ServiceDriver {
    virtual ~ServiceDriver() = default;
    virtual WHBT_RESULT query(WHBT_STATUS& status) = 0;
    virtual WHBT_RESULT poll_event(UINT64 session, WHBT_STATUS& status) = 0;
    virtual WHBT_RESULT open_signal(UINT64 session) = 0;
    virtual WHBT_RESULT close_signal(UINT64 session) = 0;
    virtual WHBT_RESULT open_media(UINT64 session) = 0;
    virtual WHBT_RESULT close_media(UINT64 session, UINT16 media_cid) = 0;
    virtual WHBT_RESULT read_signal(UINT64 session, UINT16 signal_cid, Buffer& sdu) = 0;
    virtual WHBT_RESULT send_signal(UINT64 session, UINT16 signal_cid, const Buffer& sdu) = 0;
    virtual WHBT_RESULT submit_media(UINT64 session, UINT16 media_cid, UINT64 token, const Buffer& rtp) = 0;
    virtual WHBT_RESULT cancel_media(UINT64 session, UINT16 media_cid, UINT64 token) = 0;
    virtual WHBT_RESULT poll_media(UINT64& token) = 0;
    virtual bool removed() const = 0;
};

class OfflineServiceDriver final : public ServiceDriver {
public:
    OfflineServiceDriver(OfflineDriver& driver, UINT64 owner_file);

    WHBT_RESULT query(WHBT_STATUS& status) override;
    WHBT_RESULT poll_event(UINT64 session, WHBT_STATUS& status) override;
    WHBT_RESULT open_signal(UINT64 session) override;
    WHBT_RESULT close_signal(UINT64 session) override;
    WHBT_RESULT open_media(UINT64 session) override;
    WHBT_RESULT close_media(UINT64 session, UINT16 media_cid) override;
    WHBT_RESULT read_signal(UINT64 session, UINT16 signal_cid, Buffer& sdu) override;
    WHBT_RESULT send_signal(UINT64 session, UINT16 signal_cid, const Buffer& sdu) override;
    WHBT_RESULT submit_media(UINT64 session, UINT16 media_cid, UINT64 token, const Buffer& rtp) override;
    WHBT_RESULT cancel_media(UINT64 session, UINT16 media_cid, UINT64 token) override;
    WHBT_RESULT poll_media(UINT64& token) override;
    bool removed() const override { return removed_; }
    void simulate_removal();

private:
    OfflineDriver& driver_;
    UINT64 owner_;
    bool removed_ = false;
};

// Real Windows kernel device adapter for WHBT_BTH_INTERFACE using overlapped IOCP
// and CM_Register_Notification query-remove handling.
class WinDeviceDriver final : public ServiceDriver {
public:
    WinDeviceDriver() = default;
    ~WinDeviceDriver() override;
    WinDeviceDriver(const WinDeviceDriver&) = delete;
    WinDeviceDriver& operator=(const WinDeviceDriver&) = delete;

    bool open(const std::wstring& device_interface_path);
    void close();
    bool is_open() const { return file_ != INVALID_HANDLE_VALUE; }
    bool query_remove_pending() const;

    WHBT_RESULT query(WHBT_STATUS& status) override;
    WHBT_RESULT poll_event(UINT64 session, WHBT_STATUS& status) override;
    WHBT_RESULT open_signal(UINT64 session) override;
    WHBT_RESULT close_signal(UINT64 session) override;
    WHBT_RESULT open_media(UINT64 session) override;
    WHBT_RESULT close_media(UINT64 session, UINT16 media_cid) override;
    WHBT_RESULT read_signal(UINT64 session, UINT16 signal_cid, Buffer& sdu) override;
    WHBT_RESULT send_signal(UINT64 session, UINT16 signal_cid, const Buffer& sdu) override;
    WHBT_RESULT submit_media(UINT64 session, UINT16 media_cid, UINT64 token, const Buffer& rtp) override;
    WHBT_RESULT cancel_media(UINT64 session, UINT16 media_cid, UINT64 token) override;
    WHBT_RESULT poll_media(UINT64& token) override;
    bool removed() const override { return removed_; }

private:
    static DWORD CALLBACK on_notify(HCMNOTIFICATION, PVOID ctx, CM_NOTIFY_ACTION action,
                                    PCM_NOTIFY_EVENT_DATA, DWORD);
    WHBT_RESULT sync_ioctl(DWORD code, const Buffer& input, Buffer* output, DWORD* returned);
    static WHBT_RESULT map_win32(DWORD error);

    HANDLE file_ = INVALID_HANDLE_VALUE;
    HANDLE port_ = nullptr;
    HANDLE query_remove_event_ = nullptr;
    HANDLE event_ev_ = nullptr;
    HCMNOTIFICATION notify_ = nullptr;
    OVERLAPPED event_io_{};
    Buffer event_in_;
    Buffer event_out_;
    bool event_pending_ = false;
    OVERLAPPED media_io_{};
    Buffer media_buf_;
    UINT64 media_token_ = 0;
    bool media_pending_ = false;
    bool removed_ = false;
};

// Serialized per-device service session orchestrator.
// Connects PcmRingBuffer + L2capLink + ABI v1 ServiceDriver + UI Snapshot/Notifications.
class ServiceEngine {
public:
    explicit ServiceEngine(bool enable_abr = false,
                           std::function<a2dp::L2capLink::Time()> clock = a2dp::L2capLink::Clock::now);

    bool attach(ServiceDriver& driver, bool initiate);
    void detach();
    void set_profile(ListeningProfile profile);
    void set_requested_codec(a2dp_codec_id codec);

    // Feed interleaved stereo S16LE PCM frames into the bounded ring.
    size_t push_pcm(const int16_t* stereo_pcm, size_t frames, uint32_t sample_rate);
    // Advance signaling, channel opens/closes, PCM encoding, and async media completion.
    bool step();
    bool suspend();
    bool resume();
    bool close();
    void on_device_removed();

    const SessionSnapshot& snapshot() const { return snapshot_; }
    bool take_notification(CodecNotification& out);
    const a2dp::L2capLink& link() const { return link_; }
    const PcmRingBuffer& pcm_ring() const { return pcm_; }

private:
    void handle_status_change(const WHBT_STATUS& st);
    void update_snapshot(const std::string& fallback_reason_hint = {});
    uint32_t estimate_target_bitrate_kbps(const Buffer& rtp) const;

    ServiceDriver* driver_ = nullptr;
    WHBT_STATUS status_{};
    bool initiate_ = false;
    bool signal_connected_ = false;
    bool media_requested_driver_ = false;
    bool media_connected_ = false;
    bool in_flight_ = false;
    UINT64 in_flight_kernel_token_ = 0;
    UINT64 in_flight_link_token_ = 0;
    UINT64 next_kernel_token_ = 0;
    uint32_t last_bitrate_kbps_ = 0;
    uint32_t input_sample_rate_ = 0;

    a2dp_codec_id last_confirmed_codec_ = A2DP_SEL_NONE;
    uint64_t last_notified_session_ = 0;
    a2dp_codec_id last_notified_codec_ = A2DP_SEL_NONE;
    std::deque<CodecNotification> notifications_;

    PcmRingBuffer pcm_;
    a2dp::L2capLink link_;
    SessionSnapshot snapshot_{};
};

} // namespace whbt

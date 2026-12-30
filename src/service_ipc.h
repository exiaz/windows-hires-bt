#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace whbt {

inline constexpr const wchar_t* kDefaultIpcPipeName = L"\\\\.\\pipe\\WindowsHiResBtIpcV1";
inline constexpr const wchar_t* kIpcPipeSddl = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;IU)";
inline constexpr uint32_t kIpcMagic = 0x49424857u; // "WHBI"
inline constexpr uint16_t kIpcVersion = 1u;
inline constexpr uint32_t kIpcMaxPayload = 16384u;
inline constexpr size_t kIpcMaxDevices = 16u;

enum class IpcCmd : uint16_t {
    Ping = 1,
    GetStatus = 2,
    ListDevices = 3,
    SelectDevice = 4,
    SetProfile = 5,
    SetPreferences = 6,
    SetLdacQuality = 7,
    Reconnect = 8,
    RollbackLastGood = 9,
    PollNotification = 10,
    GetDiagnostics = 11,
    SimControl = 12,
};

enum class IpcStatus : uint32_t {
    Ok = 0,
    InvalidRequest = 1,
    UnsupportedVersion = 2,
    UnknownCommand = 3,
    NotFound = 4,
    NotReady = 5,
    Busy = 6,
    Denied = 7,
    Failed = 8,
};

enum class IpcSimAction : uint8_t {
    None = 0,
    TriggerLdacReject = 1,
    ClearLdacReject = 2,
    TriggerCongestionFallback = 3,
    ToggleRadioStall = 4,
    DisconnectSink = 5,
    ReconnectSink = 6,
    SetSourceRate44 = 7,
    SetSourceRate48 = 8,
    SetSourceRate96 = 9,
    ToggleSilence = 10,
};

#pragma pack(push, 1)

struct IpcHeader {
    uint32_t magic;
    uint16_t version;
    uint16_t cmd;
    uint32_t payload_size;
    uint32_t status;
};

struct IpcPingResp {
    uint32_t protocol_version;
    uint32_t flags; // bit0=simulated, bit1=has_active_device, bit2=driver_connected
    uint64_t uptime_ms;
};

struct IpcDeviceKeyReq {
    char device_key[40];
};

struct IpcSetProfileReq {
    char device_key[40];
    uint8_t profile; // 0=HighQuality, 1=LowLatency
    uint8_t reserved[3];
};

struct IpcSetQualityReq {
    char device_key[40];
    uint8_t quality; // 0=HQ, 1=SQ, 2=MQ
    uint8_t reserved[3];
};

struct IpcSetPreferencesReq {
    char device_key[40];
    uint8_t allow_ldac;
    uint8_t ldac_quality;
    uint8_t ldac_abr_max_quality;
    uint8_t enable_abr;
    uint8_t ldac_sample_format;
    uint8_t sbc_cm_mask;
    uint8_t sbc_max_bitpool;
    uint8_t renegotiate_now;
    uint32_t ldac_pref_rate;
    uint32_t sbc_pref_rate;
    uint32_t idle_suspend_ms;
};

struct IpcSimControlReq {
    uint8_t action;
    uint8_t reserved[3];
};

struct IpcDeviceEntry {
    char device_key[40];
    char display_name[96];
    uint8_t binding_kind; // 0=MicrosoftInbox, 1=CustomDriver, 2=OtherOrUnknown
    uint8_t present;
    uint8_t is_active;
    uint8_t has_saved_prefs;
    uint8_t profile;
    uint8_t allow_ldac;
    uint8_t enable_abr;
    uint8_t has_last_good;
    uint32_t ldac_pref_rate;
    uint8_t ldac_quality;
    uint8_t sbc_cm_mask;
    uint8_t sbc_max_bitpool;
    uint8_t reserved;
};

struct IpcDeviceListResp {
    uint32_t count;
    uint32_t active_index; // 0xFFFFFFFF if none
    IpcDeviceEntry entries[kIpcMaxDevices];
};

struct IpcStatusResp {
    uint64_t session_id;
    uint64_t snapshot_seq;
    uint64_t uptime_ms;
    uint32_t flags; // bit0=simulated, bit1=resampling, bit2=pending_renegotiation, bit3=idle_suspended, bit4=abr_enabled, bit5=has_last_good, bit6=hfp_active, bit7=audio_feed_active
    uint8_t state;  // ConnectionState
    uint8_t profile;
    uint8_t requested_codec;
    uint8_t active_codec;
    uint8_t binding_kind;
    uint8_t source_format;
    uint8_t active_sbc_bitpool;
    uint8_t active_sbc_channel_mode;
    int32_t active_ldac_eqmid;
    uint32_t sample_rate;
    uint32_t source_sample_rate;
    uint32_t target_bitrate_kbps;
    // Discovered peer capabilities
    uint8_t peer_discovered;
    uint8_t peer_supports_ldac;
    uint8_t peer_ldac_freq_mask;
    uint8_t peer_ldac_cm_mask;
    uint8_t peer_supports_sbc;
    uint8_t peer_sbc_freq_mask;
    uint8_t peer_sbc_cm_mask;
    uint8_t peer_sbc_min_bitpool;
    uint8_t peer_sbc_max_bitpool;
    uint8_t peer_supports_aac;
    uint8_t peer_supports_delay_reporting;
    uint8_t reserved;
    uint16_t peer_delay_100us;
    uint16_t reserved2;
    // Counters
    uint64_t tx_submitted;
    uint64_t tx_completed;
    uint64_t tx_failed;
    uint64_t tx_cancelled;
    uint64_t tx_dropped;
    uint64_t bitrate_change_count;
    uint64_t pcm_underruns;
    uint64_t pcm_overruns;
    uint64_t pacer_stall_clamps;
    // Active device identity & human-readable status
    char device_key[40];
    char device_name[96];
    char fallback_reason[96];
    char monitored_endpoint[96];
};

struct IpcNotificationResp {
    uint8_t has_notification;
    uint8_t previous_codec;
    uint8_t new_codec;
    uint8_t reserved;
    uint64_t session_id;
    char device_name[96];
    char reason[96];
};

#pragma pack(pop)

static_assert(sizeof(IpcHeader) == 16, "IpcHeader wire size must be 16 bytes");

void copy_fixed_str(char* dst, size_t cap, const std::string& src) noexcept;
std::string read_fixed_str(const char* src, size_t cap);

using IpcHandler = std::function<IpcStatus(
    IpcCmd cmd, const std::vector<uint8_t>& request, std::vector<uint8_t>& response)>;

// Local Windows Named Pipe server with restricted SY/BA/IU DACL and PIPE_REJECT_REMOTE_CLIENTS.
class ServiceIpcServer {
public:
    ServiceIpcServer() = default;
    ~ServiceIpcServer();
    ServiceIpcServer(const ServiceIpcServer&) = delete;
    ServiceIpcServer& operator=(const ServiceIpcServer&) = delete;

    bool start(const std::wstring& pipe_name, IpcHandler handler, std::string& error);
    void stop();
    bool running() const noexcept { return running_.load(); }
    const std::wstring& pipe_name() const noexcept { return pipe_name_; }

private:
    void worker_loop();
    void handle_client(void* pipe_handle);

    std::wstring pipe_name_;
    IpcHandler handler_;
    void* pipe_handle_ = nullptr;
    void* stop_event_ = nullptr;
    std::atomic<bool> running_{false};
    std::thread worker_;
};

// Typed client for the WindowsHiResBt local Named Pipe service.
class ServiceIpcClient {
public:
    explicit ServiceIpcClient(std::wstring pipe_name = kDefaultIpcPipeName);

    bool call(IpcCmd cmd, const void* req, size_t req_size,
              std::vector<uint8_t>& resp, IpcStatus& out_status,
              uint32_t timeout_ms = 2000u) const;

    bool ping(IpcPingResp& out, IpcStatus& status, uint32_t timeout_ms = 2000u) const;
    bool get_status(IpcStatusResp& out, IpcStatus& status, uint32_t timeout_ms = 2000u) const;
    bool list_devices(IpcDeviceListResp& out, IpcStatus& status, uint32_t timeout_ms = 2000u) const;
    bool select_device(const std::string& device_key, IpcStatus& status, uint32_t timeout_ms = 2000u) const;
    bool set_profile(const std::string& device_key, uint8_t profile, IpcStatus& status, uint32_t timeout_ms = 2000u) const;
    bool set_preferences(const IpcSetPreferencesReq& req, IpcStatus& status, uint32_t timeout_ms = 2000u) const;
    bool set_ldac_quality(const std::string& device_key, uint8_t quality, IpcStatus& status, uint32_t timeout_ms = 2000u) const;
    bool reconnect(const std::string& device_key, IpcStatus& status, uint32_t timeout_ms = 2000u) const;
    bool rollback_last_good(const std::string& device_key, IpcStatus& status, uint32_t timeout_ms = 2000u) const;
    bool poll_notification(IpcNotificationResp& out, IpcStatus& status, uint32_t timeout_ms = 2000u) const;
    bool get_diagnostics(std::string& out_text, IpcStatus& status, uint32_t timeout_ms = 2000u) const;
    bool sim_control(IpcSimAction action, IpcStatus& status, uint32_t timeout_ms = 2000u) const;

private:
    std::wstring pipe_name_;
};

} // namespace whbt

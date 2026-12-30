#pragma once

#include "driver_contract.h"

#include <deque>
#include <vector>

namespace whbt {

using Buffer = std::vector<UINT8>;

// Service-side serialization. The IOCTL code determines the meaning of the body.
Buffer request(UINT64 session = 0, UINT16 cid = 0, UINT64 token = 0, const Buffer& data = {});
bool decode_status(const Buffer& buffer, size_t returned, WHBT_STATUS& status);

struct Reply {
    WHBT_RESULT result;
    size_t bytes = 0;
};

// Single-owner simulation. One instance represents one authorized file and link.
// All calls are serialized. The completion port is never associated with a device.
class OfflineDriver {
public:
    explicit OfflineDriver(WHBT_BINDING binding);
    ~OfflineDriver();
    OfflineDriver(const OfflineDriver&) = delete;
    OfflineDriver& operator=(const OfflineDriver&) = delete;

    Reply ioctl(UINT64 file, UINT32 access, UINT32 code, Buffer& system_buffer,
                size_t input_size, size_t output_size);
    bool receive_signal(const UINT8* data, size_t size);
    bool take_signal(Buffer& packet);
    void set_streaming(bool active);
    bool open_signal_channel(UINT16 cid, UINT16 mtu);
    bool open_media_channel(UINT16 cid, UINT16 mtu);
    void close_media_channel();
    void close_signal_channel();
    bool consume_open_signal_request();
    bool consume_open_media_request();
    const Buffer& pending_data() const { return media_; }

    // Peer-side completion and service-side dequeue are separate events.
    bool post(UINT64 session, UINT64 token, bool success);
    WHBT_RESULT poll(UINT64& token);
    void shutdown();

private:
    WHBT_BINDING binding_;
    HANDLE port_;
    std::deque<Buffer> incoming_;
    std::deque<Buffer> outgoing_;
    Buffer media_;
    UINT64 last_token_ = 0;
    bool cancelled_ = false;
    bool posted_ = false;
    bool event_dirty_ = false;
    bool open_signal_req_ = false;
    bool open_media_req_ = false;
};

} // namespace whbt

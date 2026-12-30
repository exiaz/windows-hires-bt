#pragma once

#include "l2cap_link.h"

#include <windows.h>

namespace a2dp {

enum class Wake { Idle, Timer, Interrupted, Failed };

// Use with a real steady clock. The owner can interrupt the wait for I/O or stop.
class LinkTimer {
public:
    LinkTimer();
    ~LinkTimer();
    LinkTimer(const LinkTimer&) = delete;
    LinkTimer& operator=(const LinkTimer&) = delete;

    Wake wait(L2capLink& link, HANDLE interrupt);

private:
    HANDLE timer_;
};

} // namespace a2dp

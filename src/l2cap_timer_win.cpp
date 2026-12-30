#include "l2cap_timer_win.h"

namespace a2dp {

LinkTimer::LinkTimer() {
    constexpr DWORD access = SYNCHRONIZE | TIMER_MODIFY_STATE;
    timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, access);
    if (!timer_ && GetLastError() == ERROR_INVALID_PARAMETER)
        timer_ = CreateWaitableTimerExW(nullptr, nullptr, 0, access);
}

LinkTimer::~LinkTimer() {
    if (timer_) CloseHandle(timer_);
}

Wake LinkTimer::wait(L2capLink& link, HANDLE interrupt) {
    if (!timer_ || !interrupt) return Wake::Failed;
    const auto due = link.next_deadline();
    if (due == (L2capLink::Time::max)()) return Wake::Idle;
    HANDLE handles[] = {interrupt, timer_};
    using Units = std::chrono::duration<LONGLONG, std::ratio<1, 10000000>>;
    do {
        const auto delay = std::chrono::ceil<Units>(due - L2capLink::Clock::now());
        LARGE_INTEGER relative{};
        relative.QuadPart = delay.count() > 0 ? -delay.count() : -1;
        if (!SetWaitableTimer(timer_, &relative, 0, nullptr, nullptr, FALSE)) return Wake::Failed;
        const auto result = WaitForMultipleObjects(2, handles, FALSE, 6000);
        if (result != WAIT_OBJECT_0 + 1) {
            CancelWaitableTimer(timer_);
            return result == WAIT_OBJECT_0 ? Wake::Interrupted : Wake::Failed;
        }
    } while (L2capLink::Clock::now() < due);
    link.dispatch();
    return Wake::Timer;
}

} // namespace a2dp

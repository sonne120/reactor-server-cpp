#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <queue>
#include <unordered_set>
#include <vector>

namespace rs {

using Clock = std::chrono::steady_clock;
using Duration = Clock::duration;

struct TimerId {
    std::uint64_t seq = 0;
    explicit operator bool() const noexcept { return seq != 0; }
};

// Min-heap of deadlines owned by one EventLoop. Cancellation is lazy:
// a cancelled id is skipped when it reaches the top. O(log n) add/fire.
class TimerQueue {
public:
    using Task = std::function<void()>;

    TimerId add(Clock::time_point when, Duration interval, Task task);
    void cancel(TimerId id);

    // Milliseconds until the next live deadline (clamped), or nullopt when empty.
    std::optional<int> msUntilNext(Clock::time_point now) const;

    // Runs every expired timer; repeating ones are re-armed. Returns how many ran.
    std::size_t runExpired(Clock::time_point now);

    std::size_t size() const noexcept { return live_.size(); }

private:
    struct Entry {
        Clock::time_point when;
        std::uint64_t seq;
        Duration interval;
        Task task;
        bool operator>(const Entry &o) const noexcept { return when != o.when ? when > o.when : seq > o.seq; }
    };
    void dropCancelledTop() const;

    mutable std::priority_queue<Entry, std::vector<Entry>, std::greater<>> heap_;
    std::unordered_set<std::uint64_t> live_;
    std::uint64_t nextSeq_ = 1;
};

} // namespace rs

#include "rs/io/timer_queue.hpp"

#include <algorithm>

namespace rs {

TimerId TimerQueue::add(Clock::time_point when, Duration interval, Task task)
{
    const std::uint64_t seq = nextSeq_++;
    heap_.push({when, seq, interval, std::move(task)});
    live_.insert(seq);
    return TimerId{seq};
}

void TimerQueue::cancel(TimerId id) { live_.erase(id.seq); }

void TimerQueue::dropCancelledTop() const
{
    while (!heap_.empty() && !live_.contains(heap_.top().seq)) heap_.pop();
}

std::optional<int> TimerQueue::msUntilNext(Clock::time_point now) const
{
    dropCancelledTop();
    if (heap_.empty()) return std::nullopt;
    const auto d = std::chrono::ceil<std::chrono::milliseconds>(heap_.top().when - now).count();
    return int(std::clamp<long long>(d, 0, 60'000));
}

std::size_t TimerQueue::runExpired(Clock::time_point now)
{
    // Collect first: a task may add or cancel timers.
    std::vector<Entry> due;
    for (dropCancelledTop(); !heap_.empty() && heap_.top().when <= now; dropCancelledTop()) {
        due.push_back(std::move(const_cast<Entry &>(heap_.top())));
        heap_.pop();
    }
    std::size_t ran = 0;
    for (Entry &e : due) {
        if (!live_.contains(e.seq)) continue;            // cancelled by an earlier task in this batch
        if (e.interval == Duration::zero()) live_.erase(e.seq);
        e.task();
        ++ran;
        if (e.interval != Duration::zero() && live_.contains(e.seq)) {
            e.when = now + e.interval;
            heap_.push(std::move(e));
        }
    }
    return ran;
}

} // namespace rs

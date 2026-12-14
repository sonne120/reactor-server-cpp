#pragma once

#include "rs/core/noncopyable.hpp"
#include "rs/core/unique_fd.hpp"
#include "rs/io/poller.hpp"
#include "rs/io/timer_queue.hpp"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace rs {

class Channel;

// One loop per thread: I/O events, timers, posted tasks.
class EventLoop : NonCopyable {
public:
    using Task = std::function<void()>;

    explicit EventLoop(PollerKind kind = PollerKind::Auto);
    ~EventLoop();

    void loop();
    void quit();                                   // thread-safe

    void runInLoop(Task task);                     // now if on the loop thread, else queued
    void queueInLoop(Task task);                   // always after the current iteration

    TimerId runAfter(Duration delay, Task task);
    TimerId runEvery(Duration interval, Task task);
    void cancel(TimerId id);                       // thread-safe

    bool isInLoopThread() const noexcept { return owner_ == std::this_thread::get_id(); }
    void assertInLoopThread() const;
    const char *pollerName() const noexcept { return poller_->name(); }
    std::uint64_t iterations() const noexcept { return iterations_.load(std::memory_order_relaxed); }

    void updateChannel(Channel *ch);
    void removeChannel(Channel *ch);
    bool hasChannel(const Channel *ch) const;

    // The loop running on the calling thread, if any.
    static EventLoop *current() noexcept;

private:
    void wakeup();
    void drainWakeup();
    void runPending();

    std::thread::id owner_;
    std::unique_ptr<Poller> poller_;
    TimerQueue timers_;
    std::atomic<bool> quit_{false};
    std::atomic<bool> looping_{false};
    std::atomic<std::uint64_t> iterations_{0};

    // Waker: eventfd on Linux, else a pipe.
    UniqueFd wakeRead_, wakeWrite_;
    std::unique_ptr<Channel> wakeChannel_;

    std::mutex mutex_;
    std::vector<Task> pending_;
    bool runningPending_ = false;
    std::vector<Channel *> active_;
};

} // namespace rs

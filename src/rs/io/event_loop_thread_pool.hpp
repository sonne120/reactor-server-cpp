#pragma once

#include "rs/core/noncopyable.hpp"
#include "rs/io/event_loop.hpp"

#include <condition_variable>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace rs {

// One sub-reactor per thread ("one loop per thread"). The main loop accepts,
// the pool loops own the connections.
class EventLoopThreadPool : NonCopyable {
public:
    EventLoopThreadPool(EventLoop *base, std::size_t threads, PollerKind kind);
    ~EventLoopThreadPool();

    void start();
    void stop();
    EventLoop *next();                    // round-robin; the base loop when threads == 0
    std::vector<EventLoop *> loops() const;
    std::size_t size() const noexcept { return loops_.size(); }

private:
    EventLoop *base_;
    std::size_t threads_;
    PollerKind kind_;
    std::vector<std::thread> workers_;
    std::vector<EventLoop *> loops_;
    std::size_t next_ = 0;
    std::mutex mutex_;
    std::condition_variable ready_;
    // A loop must not be destroyed while another thread is still inside its quit():
    // each worker waits for this flag after loop() returns.
    bool released_ = false;
    std::condition_variable release_;
};

} // namespace rs

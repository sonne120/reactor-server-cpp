#include "rs/io/event_loop_thread_pool.hpp"

#include "rs/core/log.hpp"

namespace rs {

EventLoopThreadPool::EventLoopThreadPool(EventLoop *base, std::size_t threads, PollerKind kind)
    : base_(base), threads_(threads), kind_(kind)
{
}

EventLoopThreadPool::~EventLoopThreadPool() { stop(); }

void EventLoopThreadPool::start()
{
    base_->assertInLoopThread();
    for (std::size_t i = 0; i < threads_; ++i) {
        workers_.emplace_back([this] {
            EventLoop loop(kind_);
            {
                const std::lock_guard lock(mutex_);
                loops_.push_back(&loop);
            }
            ready_.notify_all();
            loop.loop();
            std::unique_lock lock(mutex_);
            release_.wait(lock, [this] { return released_; });
        });
    }
    std::unique_lock lock(mutex_);
    ready_.wait(lock, [this] { return loops_.size() == threads_; });
}

void EventLoopThreadPool::stop()
{
    for (EventLoop *l : loops_) l->quit();
    {
        const std::lock_guard lock(mutex_);
        released_ = true;
    }
    release_.notify_all();
    for (std::thread &t : workers_)
        if (t.joinable()) t.join();
    workers_.clear();
    loops_.clear();
}

EventLoop *EventLoopThreadPool::next()
{
    base_->assertInLoopThread();
    if (loops_.empty()) return base_;
    EventLoop *l = loops_[next_];
    next_ = (next_ + 1) % loops_.size();
    return l;
}

std::vector<EventLoop *> EventLoopThreadPool::loops() const
{
    return loops_.empty() ? std::vector<EventLoop *>{base_} : loops_;
}

} // namespace rs

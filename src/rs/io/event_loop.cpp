#include "rs/io/event_loop.hpp"

#include "rs/core/error.hpp"
#include "rs/core/log.hpp"
#include "rs/io/channel.hpp"

#include <cassert>
#include <cstdint>
#include <fcntl.h>
#include <stdexcept>
#include <string_view>

#if defined(__linux__)
#  include <sys/eventfd.h>
#endif

namespace rs {
namespace {
thread_local EventLoop *t_loop = nullptr;

void setNonBlockCloexec(int fd)
{
    ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
    ::fcntl(fd, F_SETFD, FD_CLOEXEC);
}
} // namespace

EventLoop::EventLoop(PollerKind kind) : owner_(std::this_thread::get_id()), poller_(Poller::create(kind))
{
    if (t_loop) throw std::logic_error("another EventLoop already exists in this thread");
    t_loop = this;

#if defined(__linux__)
    // eventfd: one fd, 8-byte counter. Not pollable through libkqueue, so kqueue gets the pipe.
    if (std::string_view(poller_->name()) != "kqueue") {
        const int efd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        if (efd < 0) throwErrno("eventfd");
        wakeRead_.reset(efd);
    }
#endif
    if (!wakeRead_) {
        int p[2];
        if (::pipe(p) < 0) throwErrno("pipe");
        setNonBlockCloexec(p[0]);
        setNonBlockCloexec(p[1]);
        wakeRead_.reset(p[0]);
        wakeWrite_.reset(p[1]);
    }
    wakeChannel_ = std::make_unique<Channel>(this, wakeRead_.get());
    wakeChannel_->onRead([this] { drainWakeup(); });
    wakeChannel_->enableReading();
}

EventLoop::~EventLoop()
{
    wakeChannel_->disableAll();
    wakeChannel_->remove();
    t_loop = nullptr;
}

EventLoop *EventLoop::current() noexcept { return t_loop; }

void EventLoop::assertInLoopThread() const
{
    if (!isInLoopThread()) throw std::logic_error("EventLoop used from a foreign thread");
}

void EventLoop::loop()
{
    assertInLoopThread();
    looping_ = true;
    log::debug("event loop started (", poller_->name(), ")");
    while (!quit_.load(std::memory_order_acquire)) {
        active_.clear();
        const int timeout = timers_.msUntilNext(Clock::now()).value_or(10'000);
        poller_->poll(timeout, active_);
        for (Channel *ch : active_) ch->handleEvent();
        timers_.runExpired(Clock::now());
        runPending();
        iterations_.fetch_add(1, std::memory_order_relaxed);
    }
    runPending();                                   // let queued cleanups (close, destroy) finish
    looping_ = false;
}

void EventLoop::quit()
{
    quit_.store(true, std::memory_order_release);
    if (!isInLoopThread()) wakeup();
}

void EventLoop::runInLoop(Task task)
{
    if (isInLoopThread()) task();
    else queueInLoop(std::move(task));
}

void EventLoop::queueInLoop(Task task)
{
    {
        const std::lock_guard lock(mutex_);
        pending_.push_back(std::move(task));
    }
    // Wake if posted from another thread, or from a pending task (else it waits a full poll).
    if (!isInLoopThread() || runningPending_) wakeup();
}

void EventLoop::runPending()
{
    std::vector<Task> tasks;
    runningPending_ = true;
    {
        const std::lock_guard lock(mutex_);
        tasks.swap(pending_);                       // run outside the lock: tasks may post more
    }
    for (Task &t : tasks) t();
    runningPending_ = false;
}

TimerId EventLoop::runAfter(Duration delay, Task task)
{
    // TimerQueue is loop-local; ids are reserved via the queue on the loop thread.
    if (isInLoopThread()) return timers_.add(Clock::now() + delay, Duration::zero(), std::move(task));
    throw std::logic_error("runAfter must be called on the loop thread; use runInLoop");
}

TimerId EventLoop::runEvery(Duration interval, Task task)
{
    assertInLoopThread();
    return timers_.add(Clock::now() + interval, interval, std::move(task));
}

void EventLoop::cancel(TimerId id)
{
    runInLoop([this, id] { timers_.cancel(id); });
}

void EventLoop::updateChannel(Channel *ch)
{
    assert(ch->loop() == this);
    assertInLoopThread();
    poller_->update(ch);
}

void EventLoop::removeChannel(Channel *ch)
{
    assert(ch->loop() == this);
    assertInLoopThread();
    poller_->remove(ch);
}

bool EventLoop::hasChannel(const Channel *ch) const { return poller_->has(ch); }

void EventLoop::wakeup()
{
    const std::uint64_t one = 1;
    if (wakeWrite_) {
        [[maybe_unused]] const ssize_t n = ::write(wakeWrite_.get(), &one, 1);   // EAGAIN: a wake is already pending
    } else {
        [[maybe_unused]] const ssize_t n = ::write(wakeRead_.get(), &one, sizeof one);   // eventfd counter
    }
}

void EventLoop::drainWakeup()
{
    char buf[256];
    while (::read(wakeRead_.get(), buf, sizeof buf) > 0) {
    }
}

} // namespace rs

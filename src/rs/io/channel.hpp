#pragma once

#include "rs/core/noncopyable.hpp"

#include <cstdint>
#include <functional>
#include <memory>

namespace rs {

class EventLoop;

namespace ev {
inline constexpr std::uint32_t None     = 0;
inline constexpr std::uint32_t Readable = 1u << 0;
inline constexpr std::uint32_t Writable = 1u << 1;
inline constexpr std::uint32_t Error    = 1u << 2;
inline constexpr std::uint32_t Hangup   = 1u << 3;
} // namespace ev

// One fd's registration in one EventLoop (Observer of readiness events).
// Not owning: the fd belongs to whoever owns the Channel.
class Channel : NonCopyable {
public:
    using Callback = std::function<void()>;

    Channel(EventLoop *loop, int fd) noexcept : loop_(loop), fd_(fd) {}
    ~Channel();

    void onRead(Callback cb)  { readCb_ = std::move(cb); }
    void onWrite(Callback cb) { writeCb_ = std::move(cb); }
    void onClose(Callback cb) { closeCb_ = std::move(cb); }
    void onError(Callback cb) { errorCb_ = std::move(cb); }

    // Guards against the owner being destroyed while one of its callbacks runs.
    void tie(const std::shared_ptr<void> &owner) { tie_ = owner; tied_ = true; }

    void enableReading()  { interest_ |= ev::Readable; update(); }
    void disableReading() { interest_ &= ~ev::Readable; update(); }
    void enableWriting()  { interest_ |= ev::Writable; update(); }
    void disableWriting() { interest_ &= ~ev::Writable; update(); }
    void disableAll()     { interest_ = ev::None; update(); }
    void remove();

    bool isWriting() const noexcept { return interest_ & ev::Writable; }
    bool isReading() const noexcept { return interest_ & ev::Readable; }
    bool isNoneEvent() const noexcept { return interest_ == ev::None; }

    int fd() const noexcept { return fd_; }
    std::uint32_t interest() const noexcept { return interest_; }
    EventLoop *loop() const noexcept { return loop_; }

    // Poller bookkeeping.
    void setReady(std::uint32_t r) noexcept { ready_ = r; }
    int pollerState() const noexcept { return state_; }
    void setPollerState(int s) noexcept { state_ = s; }

    void handleEvent();

private:
    void update();
    void dispatch();

    EventLoop *loop_;
    const int fd_;
    std::uint32_t interest_ = ev::None;
    std::uint32_t ready_ = ev::None;
    int state_ = -1;
    bool tied_ = false;
    bool handling_ = false;
    bool added_ = false;
    std::weak_ptr<void> tie_;
    Callback readCb_, writeCb_, closeCb_, errorCb_;
};

} // namespace rs

#pragma once

#include "rs/core/noncopyable.hpp"
#include "rs/core/unique_fd.hpp"

#include <functional>
#include <initializer_list>
#include <memory>

namespace rs {

class Channel;
class EventLoop;

// Turns POSIX signals into ordinary loop events (self-pipe trick): the handler
// only write()s the signal number, which is async-signal-safe; the callback
// then runs on the loop thread where anything is allowed.
class SignalWatcher : NonCopyable {
public:
    SignalWatcher(EventLoop *loop, std::initializer_list<int> signals, std::function<void(int)> cb);
    ~SignalWatcher();

private:
    void handleRead();

    EventLoop *loop_;
    UniqueFd read_, write_;
    std::unique_ptr<Channel> channel_;
    std::function<void(int)> cb_;
};

} // namespace rs

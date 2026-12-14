#pragma once

#include "rs/core/noncopyable.hpp"
#include "rs/core/unique_fd.hpp"

#include <functional>
#include <initializer_list>
#include <memory>

namespace rs {

class Channel;
class EventLoop;

// POSIX signals as loop events (self-pipe).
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

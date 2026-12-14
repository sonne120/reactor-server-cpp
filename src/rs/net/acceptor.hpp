#pragma once

#include "rs/core/noncopyable.hpp"
#include "rs/core/unique_fd.hpp"
#include "rs/io/channel.hpp"
#include "rs/net/inet_address.hpp"

#include <functional>

namespace rs {

class EventLoop;

// Acceptor (Schmidt's Acceptor-Connector): owns the listening socket, turns
// readiness into connected sockets and hands them off. Knows nothing about protocols.
class Acceptor : NonCopyable {
public:
    using NewConnection = std::function<void(UniqueFd fd, const InetAddress &peer)>;

    Acceptor(EventLoop *loop, const InetAddress &listenAddr, bool reusePort);
    ~Acceptor();

    void onNewConnection(NewConnection cb) { cb_ = std::move(cb); }
    void listen();
    bool listening() const noexcept { return listening_; }
    InetAddress localAddress() const;

private:
    void handleRead();

    EventLoop *loop_;
    UniqueFd socket_;
    Channel channel_;
    NewConnection cb_;
    bool listening_ = false;
    UniqueFd spareFd_;        // reserved fd for graceful EMFILE handling
};

} // namespace rs

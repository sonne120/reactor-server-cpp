#pragma once

#include "rs/core/noncopyable.hpp"
#include "rs/core/unique_fd.hpp"
#include "rs/io/channel.hpp"
#include "rs/io/timer_queue.hpp"
#include "rs/net/callbacks.hpp"
#include "rs/net/inet_address.hpp"

#include <chrono>
#include <memory>
#include <string>

namespace rs {

class EventLoop;

// Connector (Acceptor-Connector, active side) + automatic reconnect.
//
//   Disconnected --connect()--> Connecting --writable & SO_ERROR==0--> Connected
//        ^                          |  error / timeout                     |
//        +---- retry after backoff -+--------------------------------------+ (peer closed)
//
// Backoff: 250 ms doubling to 30 s, with +-25 % jitter so restarted clients don't stampede.
class TcpClient : NonCopyable {
public:
    enum class State { Disconnected, Connecting, Connected };

    struct Options {
        std::chrono::milliseconds initialBackoff{250};
        std::chrono::milliseconds maxBackoff{30'000};
        std::chrono::milliseconds connectTimeout{5'000};
        bool reconnect = true;
    };

    TcpClient(EventLoop *loop, InetAddress server, std::string name, Options options);
    TcpClient(EventLoop *loop, InetAddress server, std::string name) : TcpClient(loop, server, std::move(name), Options{}) {}
    ~TcpClient();

    void setConnectionCallback(ConnectionCallback cb) { connectionCb_ = std::move(cb); }
    void setMessageCallback(MessageCallback cb) { messageCb_ = std::move(cb); }

    void connect();
    void disconnect();                    // stop reconnecting, close gracefully
    State state() const noexcept { return state_; }
    TcpConnectionPtr connection() const { return conn_; }
    int attempts() const noexcept { return attempts_; }

private:
    void startConnect();
    void handleConnectWritable();
    void connectFailed(const char *why);
    void scheduleRetry();
    void established(UniqueFd fd);
    void connectionClosed(const TcpConnectionPtr &c);

    EventLoop *loop_;
    const InetAddress server_;
    const std::string name_;
    Options options_;
    State state_ = State::Disconnected;
    bool wanted_ = false;
    int attempts_ = 0;
    std::chrono::milliseconds backoff_;
    UniqueFd pendingFd_;
    std::unique_ptr<Channel> pendingChannel_;
    TimerId retryTimer_, timeoutTimer_;
    TcpConnectionPtr conn_;
    ConnectionCallback connectionCb_;
    MessageCallback messageCb_;
};

} // namespace rs

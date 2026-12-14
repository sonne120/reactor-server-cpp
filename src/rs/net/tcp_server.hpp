#pragma once

#include "rs/core/noncopyable.hpp"
#include "rs/io/event_loop_thread_pool.hpp"
#include "rs/net/callbacks.hpp"
#include "rs/net/inet_address.hpp"

#include <atomic>
#include <map>
#include <memory>
#include <string>

namespace rs {

class Acceptor;

// Multi-reactor TCP server:
//   base loop:  Acceptor -> pick an I/O loop (round-robin) -> create TcpConnection there
//   I/O loops:  all reads/writes of their connections, no locks on the data path
class TcpServer : NonCopyable {
public:
    struct Options {
        std::size_t ioThreads = 0;            // 0: everything on the base loop
        PollerKind poller = PollerKind::Auto;
        bool reusePort = false;
        std::size_t maxConnections = 10'000;
        bool tcpNoDelay = true;
        std::size_t maxInputBytes = 1u << 20;
    };

    TcpServer(EventLoop *base, const InetAddress &listen, std::string name, Options options);
    TcpServer(EventLoop *base, const InetAddress &listen, std::string name)
        : TcpServer(base, listen, std::move(name), Options{}) {}
    ~TcpServer();

    void setConnectionCallback(ConnectionCallback cb) { connectionCb_ = std::move(cb); }
    void setMessageCallback(MessageCallback cb) { messageCb_ = std::move(cb); }
    void setWriteCompleteCallback(WriteCompleteCallback cb) { writeCompleteCb_ = std::move(cb); }

    void start();                                   // idempotent, base loop thread
    InetAddress listenAddress() const;
    std::size_t connectionCount() const noexcept { return count_.load(); }
    std::vector<EventLoop *> ioLoops() const { return pool_.loops(); }
    EventLoop *baseLoop() const noexcept { return base_; }

private:
    void newConnection(UniqueFd fd, const InetAddress &peer);
    void removeConnection(const TcpConnectionPtr &conn);

    EventLoop *base_;
    const std::string name_;
    Options options_;
    std::unique_ptr<Acceptor> acceptor_;
    EventLoopThreadPool pool_;
    bool started_ = false;
    std::uint64_t nextId_ = 1;
    std::map<std::string, TcpConnectionPtr> connections_;   // base loop only
    std::atomic<std::size_t> count_{0};

    ConnectionCallback connectionCb_;
    MessageCallback messageCb_;
    WriteCompleteCallback writeCompleteCb_;
};

} // namespace rs

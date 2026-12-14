#pragma once

#include "rs/core/buffer.hpp"
#include "rs/core/noncopyable.hpp"
#include "rs/core/unique_fd.hpp"
#include "rs/net/callbacks.hpp"
#include "rs/net/inet_address.hpp"

#include <any>
#include <atomic>
#include <deque>
#include <memory>
#include <string>

namespace rs {

class Channel;
class EventLoop;

// One established TCP connection, owned by exactly one EventLoop.
// Public methods are thread-safe unless marked "loop thread".
//
// Output is a queue of shared, immutable chunks: a broadcast frame is encoded
// once and referenced by every subscriber's queue, then written with sendmsg(iov[]).
class TcpConnection : public std::enable_shared_from_this<TcpConnection>, NonCopyable {
public:
    enum class State { Connecting, Connected, Disconnecting, Disconnected };
    using Payload = std::shared_ptr<const std::string>;

    TcpConnection(EventLoop *loop, std::string name, UniqueFd fd, const InetAddress &local, const InetAddress &peer);
    ~TcpConnection();

    void send(std::string data);
    void send(Payload data);
    void shutdown();                          // half-close after the queue drains
    void forceClose();                        // drop everything now

    EventLoop *loop() const noexcept { return loop_; }
    const std::string &name() const noexcept { return name_; }
    const InetAddress &peer() const noexcept { return peer_; }
    const InetAddress &local() const noexcept { return local_; }
    State state() const noexcept { return state_.load(std::memory_order_acquire); }
    bool connected() const noexcept { return state() == State::Connected; }
    std::size_t queuedBytes() const noexcept { return queued_.load(std::memory_order_relaxed); }

    void setTcpNoDelay(bool on);
    void setHighWaterMark(std::size_t bytes, HighWaterMarkCallback cb) { highWater_ = bytes; highWaterCb_ = std::move(cb); }
    void setMaxInputBytes(std::size_t bytes) noexcept { maxInput_ = bytes; }

    // Per-connection protocol state (loop thread).
    std::any &context() noexcept { return context_; }

    // Wiring by TcpServer / TcpClient (loop thread).
    void setConnectionCallback(ConnectionCallback cb) { connectionCb_ = std::move(cb); }
    void setMessageCallback(MessageCallback cb) { messageCb_ = std::move(cb); }
    void setWriteCompleteCallback(WriteCompleteCallback cb) { writeCompleteCb_ = std::move(cb); }
    void setCloseCallback(CloseCallback cb) { closeCb_ = std::move(cb); }
    void connectEstablished();
    void connectDestroyed();

private:
    struct Chunk {
        Payload data;
        std::size_t offset = 0;
    };

    void handleRead();
    void handleWrite();
    void handleClose();
    void handleError();
    void sendInLoop(Payload data);
    void shutdownInLoop();
    bool flush();                              // false on fatal error

    EventLoop *loop_;
    const std::string name_;
    UniqueFd socket_;
    std::unique_ptr<Channel> channel_;
    const InetAddress local_, peer_;
    std::atomic<State> state_{State::Connecting};

    Buffer input_;
    std::deque<Chunk> output_;
    std::atomic<std::size_t> queued_{0};
    std::size_t highWater_ = 8u << 20;
    std::size_t maxInput_ = 1u << 20;
    bool aboveHighWater_ = false;

    ConnectionCallback connectionCb_;
    MessageCallback messageCb_;
    WriteCompleteCallback writeCompleteCb_;
    HighWaterMarkCallback highWaterCb_;
    CloseCallback closeCb_;
    std::any context_;
};

} // namespace rs

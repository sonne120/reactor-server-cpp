#include "rs/net/tcp_connection.hpp"

#include "rs/core/log.hpp"
#include "rs/io/channel.hpp"
#include "rs/io/event_loop.hpp"
#include "rs/net/socket_ops.hpp"

#include <cassert>
#include <cerrno>
#include <cstring>
#include <sys/uio.h>

namespace rs {

TcpConnection::TcpConnection(EventLoop *loop, std::string name, UniqueFd fd, const InetAddress &local,
                             const InetAddress &peer)
    : loop_(loop), name_(std::move(name)), socket_(std::move(fd)),
      channel_(std::make_unique<Channel>(loop, socket_.get())), local_(local), peer_(peer)
{
    channel_->onRead([this] { handleRead(); });
    channel_->onWrite([this] { handleWrite(); });
    channel_->onClose([this] { handleClose(); });
    channel_->onError([this] { handleError(); });
    sockets::setKeepAlive(socket_.get(), true);
}

TcpConnection::~TcpConnection()
{
    assert(state() == State::Disconnected);
    log::debug("connection ", name_, " destroyed");
}

void TcpConnection::setTcpNoDelay(bool on) { sockets::setTcpNoDelay(socket_.get(), on); }

void TcpConnection::connectEstablished()
{
    loop_->assertInLoopThread();
    state_ = State::Connected;
    channel_->tie(shared_from_this());
    channel_->enableReading();
    if (connectionCb_) connectionCb_(shared_from_this());
}

void TcpConnection::connectDestroyed()
{
    loop_->assertInLoopThread();
    const State s = state();
    if (s == State::Connected || s == State::Disconnecting) {   // torn down without handleClose (server exit)
        state_ = State::Disconnected;
        channel_->disableAll();
        if (connectionCb_) connectionCb_(shared_from_this());
    }
    channel_->remove();
}

// ---- outbound ---------------------------------------------------------------

void TcpConnection::send(std::string data) { send(std::make_shared<const std::string>(std::move(data))); }

void TcpConnection::send(Payload data)
{
    if (state() != State::Connected || !data || data->empty()) return;
    if (loop_->isInLoopThread()) {
        sendInLoop(std::move(data));
    } else {
        loop_->queueInLoop([self = shared_from_this(), d = std::move(data)]() mutable { self->sendInLoop(std::move(d)); });
    }
}

void TcpConnection::sendInLoop(Payload data)
{
    loop_->assertInLoopThread();
    if (state() == State::Disconnected) return;
    const std::size_t before = queued_.load(std::memory_order_relaxed);
    queued_.fetch_add(data->size(), std::memory_order_relaxed);
    output_.push_back({std::move(data), 0});

    if (!channel_->isWriting()) {             // nothing in flight: try right away, no extra poll
        if (!flush()) return;
    }
    const std::size_t now = queued_.load(std::memory_order_relaxed);
    if (now >= highWater_ && before < highWater_ && !aboveHighWater_) {
        aboveHighWater_ = true;
        if (highWaterCb_) highWaterCb_(shared_from_this(), now);
    }
}

bool TcpConnection::flush()
{
    while (!output_.empty()) {
        iovec iov[16];
        int n = 0;
        for (auto it = output_.begin(); it != output_.end() && n < 16; ++it, ++n) {
            iov[n].iov_base = const_cast<char *>(it->data->data() + it->offset);
            iov[n].iov_len = it->data->size() - it->offset;
        }
        const ssize_t w = sockets::sendv(socket_.get(), iov, n);
        if (w < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            if (errno == EINTR) continue;
            log::debug(name_, ": send: ", std::strerror(errno));
            handleClose();                    // EPIPE / ECONNRESET
            return false;
        }
        std::size_t left = std::size_t(w);
        queued_.fetch_sub(left, std::memory_order_relaxed);
        while (left > 0) {
            Chunk &c = output_.front();
            const std::size_t rest = c.data->size() - c.offset;
            if (left >= rest) {
                left -= rest;
                output_.pop_front();
            } else {
                c.offset += left;
                left = 0;
            }
        }
    }

    if (output_.empty()) {
        // Only watch EPOLLOUT while there is something to write: a level-triggered
        // writable socket would otherwise wake the loop on every iteration.
        if (channel_->isWriting()) channel_->disableWriting();
        aboveHighWater_ = false;
        if (writeCompleteCb_) loop_->queueInLoop([self = shared_from_this()] { self->writeCompleteCb_(self); });
        if (state() == State::Disconnecting) shutdownInLoop();
    } else if (!channel_->isWriting()) {
        channel_->enableWriting();
    }
    return true;
}

void TcpConnection::handleWrite()
{
    loop_->assertInLoopThread();
    if (channel_->isWriting()) flush();
}

void TcpConnection::shutdown()
{
    State expected = State::Connected;
    if (state_.compare_exchange_strong(expected, State::Disconnecting))
        loop_->runInLoop([self = shared_from_this()] { self->shutdownInLoop(); });
}

void TcpConnection::shutdownInLoop()
{
    loop_->assertInLoopThread();
    if (output_.empty()) sockets::shutdownWrite(socket_.get());   // else flush() calls us again
}

void TcpConnection::forceClose()
{
    const State s = state();
    if (s == State::Connected || s == State::Disconnecting) {
        state_ = State::Disconnecting;
        loop_->queueInLoop([self = shared_from_this()] { self->handleClose(); });
    }
}

// ---- inbound ----------------------------------------------------------------

void TcpConnection::handleRead()
{
    loop_->assertInLoopThread();
    const long n = input_.readFd(socket_.get());
    if (n > 0) {
        if (input_.readable() > maxInput_) {
            log::warn(name_, ": input buffer over ", maxInput_, " bytes, closing");
            handleClose();
            return;
        }
        if (messageCb_) messageCb_(shared_from_this(), input_);
    } else if (n == 0) {
        handleClose();                        // orderly FIN from the peer
    } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
        handleError();
        handleClose();
    }
}

void TcpConnection::handleClose()
{
    loop_->assertInLoopThread();
    if (state() == State::Disconnected) return;
    state_ = State::Disconnected;
    channel_->disableAll();
    output_.clear();
    queued_ = 0;
    const TcpConnectionPtr guard = shared_from_this();   // keep alive through the callbacks
    if (connectionCb_) connectionCb_(guard);
    if (closeCb_) closeCb_(guard);
}

void TcpConnection::handleError()
{
    const int err = sockets::socketError(socket_.get());
    if (err) log::debug(name_, ": socket error: ", std::strerror(err));
}

} // namespace rs

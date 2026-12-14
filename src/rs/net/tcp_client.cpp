#include "rs/net/tcp_client.hpp"

#include "rs/core/log.hpp"
#include "rs/io/event_loop.hpp"
#include "rs/net/socket_ops.hpp"
#include "rs/net/tcp_connection.hpp"

#include <cerrno>
#include <cstring>
#include <random>

namespace rs {

TcpClient::TcpClient(EventLoop *loop, InetAddress server, std::string name, Options options)
    : loop_(loop), server_(server), name_(std::move(name)), options_(options), backoff_(options.initialBackoff)
{
    sockets::ignoreSigPipe();
}

TcpClient::~TcpClient()
{
    loop_->assertInLoopThread();
    wanted_ = false;
    loop_->cancel(retryTimer_);
    loop_->cancel(timeoutTimer_);
    if (pendingChannel_) {
        pendingChannel_->disableAll();
        pendingChannel_->remove();
    }
    if (conn_) {
        // The loop may not run again: tear the connection down synchronously.
        conn_->setCloseCallback({});
        conn_->connectDestroyed();
    }
}

void TcpClient::connect()
{
    loop_->runInLoop([this] {
        wanted_ = true;
        if (state_ == State::Disconnected) startConnect();
    });
}

void TcpClient::disconnect()
{
    loop_->runInLoop([this] {
        wanted_ = false;
        loop_->cancel(retryTimer_);
        if (conn_) conn_->shutdown();
    });
}

void TcpClient::startConnect()
{
    ++attempts_;
    state_ = State::Connecting;
    pendingFd_ = sockets::createNonBlocking(server_.family());
    const int rc = sockets::connect(pendingFd_.get(), server_);
    const int err = rc == 0 ? 0 : errno;
    if (rc == 0 || err == EINPROGRESS || err == EINTR) {
        // Completion is signalled by writability; the real result is in SO_ERROR.
        pendingChannel_ = std::make_unique<Channel>(loop_, pendingFd_.get());
        pendingChannel_->onWrite([this] { handleConnectWritable(); });
        pendingChannel_->onError([this] { handleConnectWritable(); });
        pendingChannel_->enableWriting();
        timeoutTimer_ = loop_->runAfter(options_.connectTimeout, [this] { connectFailed("timeout"); });
        return;
    }
    connectFailed(std::strerror(err));
}

void TcpClient::handleConnectWritable()
{
    if (!pendingChannel_) return;             // error + writable can arrive in one dispatch
    loop_->cancel(timeoutTimer_);
    pendingChannel_->disableAll();
    pendingChannel_->remove();
    // Not destroyed here: we are inside its callback. Freed on the next iteration.
    loop_->queueInLoop([ch = std::shared_ptr<Channel>(std::move(pendingChannel_))] {});

    if (const int err = sockets::socketError(pendingFd_.get())) {
        connectFailed(std::strerror(err));
    } else if (sockets::isSelfConnect(pendingFd_.get())) {
        connectFailed("self-connect");
    } else {
        established(std::move(pendingFd_));
    }
}

void TcpClient::connectFailed(const char *why)
{
    loop_->cancel(timeoutTimer_);
    if (pendingChannel_) {
        pendingChannel_->disableAll();
        pendingChannel_->remove();
        loop_->queueInLoop([ch = std::shared_ptr<Channel>(std::move(pendingChannel_))] {});
    }
    pendingFd_.reset();
    state_ = State::Disconnected;
    log::warn(name_, ": connect to ", server_.toString(), " failed (", why, ")");
    scheduleRetry();
}

void TcpClient::scheduleRetry()
{
    if (!wanted_ || !options_.reconnect) return;
    static thread_local std::mt19937 rng{std::random_device{}()};
    std::uniform_real_distribution<double> jitter(0.75, 1.25);
    const auto delay = std::chrono::milliseconds(long(double(backoff_.count()) * jitter(rng)));
    backoff_ = std::min(backoff_ * 2, options_.maxBackoff);
    log::info(name_, ": retry in ", delay.count(), " ms");
    retryTimer_ = loop_->runAfter(delay, [this] {
        if (wanted_ && state_ == State::Disconnected) startConnect();
    });
}

void TcpClient::established(UniqueFd fd)
{
    state_ = State::Connected;
    backoff_ = options_.initialBackoff;
    const InetAddress local = sockets::localAddress(fd.get());
    conn_ = std::make_shared<TcpConnection>(loop_, name_, std::move(fd), local, server_);
    conn_->setTcpNoDelay(true);
    conn_->setConnectionCallback(connectionCb_);
    conn_->setMessageCallback(messageCb_);
    conn_->setCloseCallback([this](const TcpConnectionPtr &c) { connectionClosed(c); });
    conn_->connectEstablished();
}

void TcpClient::connectionClosed(const TcpConnectionPtr &c)
{
    state_ = State::Disconnected;
    loop_->queueInLoop([c] { c->connectDestroyed(); });
    conn_.reset();
    scheduleRetry();
}

} // namespace rs

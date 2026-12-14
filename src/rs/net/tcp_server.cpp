#include "rs/net/tcp_server.hpp"

#include "rs/core/log.hpp"
#include "rs/net/acceptor.hpp"
#include "rs/net/socket_ops.hpp"
#include "rs/net/tcp_connection.hpp"

namespace rs {

TcpServer::TcpServer(EventLoop *base, const InetAddress &listen, std::string name, Options options)
    : base_(base), name_(std::move(name)), options_(options),
      acceptor_(std::make_unique<Acceptor>(base, listen, options.reusePort)),
      pool_(base, options.ioThreads, options.poller)
{
    sockets::ignoreSigPipe();
    acceptor_->onNewConnection([this](UniqueFd fd, const InetAddress &peer) { newConnection(std::move(fd), peer); });
}

TcpServer::~TcpServer()
{
    base_->assertInLoopThread();
    for (auto &[_, conn] : connections_) {
        TcpConnectionPtr c = conn;
        c->loop()->runInLoop([c] { c->connectDestroyed(); });
    }
    connections_.clear();
    pool_.stop();                                   // joins I/O threads after they ran the destroy tasks
}

void TcpServer::start()
{
    if (std::exchange(started_, true)) return;
    pool_.start();
    base_->runInLoop([this] { acceptor_->listen(); });
    log::info(name_, " listening on ", acceptor_->localAddress().toString(), " (", base_->pollerName(), ", ",
              options_.ioThreads, " I/O threads)");
}

InetAddress TcpServer::listenAddress() const { return acceptor_->localAddress(); }

void TcpServer::newConnection(UniqueFd fd, const InetAddress &peer)
{
    base_->assertInLoopThread();
    if (connections_.size() >= options_.maxConnections) {
        log::warn(name_, ": connection limit ", options_.maxConnections, " reached, rejecting ", peer.toString());
        return;                                     // fd closes here (RAII)
    }
    EventLoop *io = pool_.next();
    const std::string connName = name_ + "#" + std::to_string(nextId_++);
    const InetAddress local = sockets::localAddress(fd.get());
    auto conn = std::make_shared<TcpConnection>(io, connName, std::move(fd), local, peer);
    connections_[connName] = conn;
    count_ = connections_.size();

    if (options_.tcpNoDelay) conn->setTcpNoDelay(true);
    conn->setMaxInputBytes(options_.maxInputBytes);
    conn->setConnectionCallback(connectionCb_);
    conn->setMessageCallback(messageCb_);
    conn->setWriteCompleteCallback(writeCompleteCb_);
    conn->setCloseCallback([this](const TcpConnectionPtr &c) { removeConnection(c); });
    io->runInLoop([conn] { conn->connectEstablished(); });
}

void TcpServer::removeConnection(const TcpConnectionPtr &conn)
{
    // Called on the connection's I/O loop; the map lives on the base loop.
    base_->runInLoop([this, conn] {
        connections_.erase(conn->name());
        count_ = connections_.size();
        // Destroy on its own loop *after* the current event handling finished.
        conn->loop()->queueInLoop([conn] { conn->connectDestroyed(); });
    });
}

} // namespace rs

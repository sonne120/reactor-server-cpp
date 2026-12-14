#include "rs/net/acceptor.hpp"

#include "rs/core/log.hpp"
#include "rs/io/event_loop.hpp"
#include "rs/net/socket_ops.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

namespace rs {

Acceptor::Acceptor(EventLoop *loop, const InetAddress &addr, bool reusePort)
    : loop_(loop), socket_(sockets::createNonBlocking(addr.family())), channel_(loop, socket_.get()),
      spareFd_(::open("/dev/null", O_RDONLY | O_CLOEXEC))
{
    sockets::setReuseAddr(socket_.get(), true);
    sockets::setReusePort(socket_.get(), reusePort);
    sockets::bindOrThrow(socket_.get(), addr);
    channel_.onRead([this] { handleRead(); });
}

Acceptor::~Acceptor()
{
    channel_.disableAll();
    channel_.remove();
}

void Acceptor::listen()
{
    loop_->assertInLoopThread();
    sockets::listenOrThrow(socket_.get());
    listening_ = true;
    channel_.enableReading();
}

InetAddress Acceptor::localAddress() const { return sockets::localAddress(socket_.get()); }

void Acceptor::handleRead()
{
    // Level-triggered, but drain the backlog anyway: one wake-up, many accepts.
    for (int i = 0; i < 64; ++i) {
        InetAddress peer;
        const int fd = sockets::accept(socket_.get(), &peer);
        if (fd >= 0) {
            if (cb_) cb_(UniqueFd(fd), peer);
            else ::close(fd);
            continue;
        }
        switch (errno) {
        case EAGAIN:
#if EAGAIN != EWOULDBLOCK
        case EWOULDBLOCK:
#endif
        case EINTR:
        case ECONNABORTED:
        case EPROTO:
            return;
        case EMFILE:
        case ENFILE:
            // Out of descriptors: the pending connection would keep the fd readable forever
            // (busy loop). Free the spare fd, accept and close the peer, re-reserve.
            log::warn("accept: out of file descriptors, shedding a connection");
            spareFd_.reset();
            ::close(::accept(socket_.get(), nullptr, nullptr));
            spareFd_.reset(::open("/dev/null", O_RDONLY | O_CLOEXEC));
            return;
        default:
            log::error("accept: ", std::strerror(errno));
            return;
        }
    }
}

} // namespace rs

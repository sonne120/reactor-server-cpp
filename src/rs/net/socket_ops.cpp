#include "rs/net/socket_ops.hpp"

#include "rs/core/error.hpp"

#include <csignal>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#  define MSG_NOSIGNAL 0                                    // macOS: SO_NOSIGPIPE per socket instead
#endif

namespace rs::sockets {
namespace {
#if !defined(__linux__)
void setFlags(int fd)
{
    ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
    ::fcntl(fd, F_SETFD, FD_CLOEXEC);
}
#endif
void setOpt(int fd, int level, int name, int value)
{
    ::setsockopt(fd, level, name, &value, sizeof value);
}
} // namespace

UniqueFd createNonBlocking(int family)
{
#if defined(__linux__)
    const int fd = ::socket(family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, IPPROTO_TCP);
#else
    const int fd = ::socket(family, SOCK_STREAM, IPPROTO_TCP);
    if (fd >= 0) setFlags(fd);
#endif
    if (fd < 0) throwErrno("socket");
    setNoSigPipe(fd);
    return UniqueFd(fd);
}

void bindOrThrow(int fd, const InetAddress &addr)
{
    if (addr.family() == AF_INET6) setOpt(fd, IPPROTO_IPV6, IPV6_V6ONLY, 0);    // "::" accepts v4 too
    if (::bind(fd, addr.sockaddrPtr(), addr.length()) < 0) throwErrno(("bind " + addr.toString()).c_str());
}

void listenOrThrow(int fd, int backlog)
{
    if (::listen(fd, backlog) < 0) throwErrno("listen");
}

int accept(int listenFd, InetAddress *peer)
{
    sockaddr_storage ss{};
    socklen_t len = sizeof ss;
#if defined(__linux__)
    const int fd = ::accept4(listenFd, reinterpret_cast<sockaddr *>(&ss), &len, SOCK_NONBLOCK | SOCK_CLOEXEC);
#else
    const int fd = ::accept(listenFd, reinterpret_cast<sockaddr *>(&ss), &len);
    if (fd >= 0) {
        setFlags(fd);
        setNoSigPipe(fd);
    }
#endif
    if (fd >= 0 && peer) *peer = InetAddress(reinterpret_cast<sockaddr *>(&ss), len);
    return fd;
}

int connect(int fd, const InetAddress &addr) { return ::connect(fd, addr.sockaddrPtr(), addr.length()); }

ssize_t send(int fd, const void *data, std::size_t n) { return ::send(fd, data, n, MSG_NOSIGNAL); }

ssize_t sendv(int fd, const iovec *iov, int count)
{
    msghdr msg{};
    msg.msg_iov = const_cast<iovec *>(iov);
    msg.msg_iovlen = decltype(msg.msg_iovlen)(count);
    return ::sendmsg(fd, &msg, MSG_NOSIGNAL);
}

void shutdownWrite(int fd) { ::shutdown(fd, SHUT_WR); }

void setReuseAddr(int fd, bool on) { setOpt(fd, SOL_SOCKET, SO_REUSEADDR, on); }
void setReusePort(int fd, bool on)
{
#ifdef SO_REUSEPORT
    setOpt(fd, SOL_SOCKET, SO_REUSEPORT, on);
#else
    (void)fd, (void)on;
#endif
}
void setTcpNoDelay(int fd, bool on) { setOpt(fd, IPPROTO_TCP, TCP_NODELAY, on); }
void setKeepAlive(int fd, bool on) { setOpt(fd, SOL_SOCKET, SO_KEEPALIVE, on); }
void setSendBuffer(int fd, int bytes) { setOpt(fd, SOL_SOCKET, SO_SNDBUF, bytes); }

void setNoSigPipe(int fd)
{
#ifdef SO_NOSIGPIPE
    setOpt(fd, SOL_SOCKET, SO_NOSIGPIPE, 1);
#else
    (void)fd;
#endif
}

int socketError(int fd)
{
    int err = 0;
    socklen_t len = sizeof err;
    if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) < 0) return errno;
    return err;
}

InetAddress localAddress(int fd)
{
    sockaddr_storage ss{};
    socklen_t len = sizeof ss;
    ::getsockname(fd, reinterpret_cast<sockaddr *>(&ss), &len);
    return {reinterpret_cast<sockaddr *>(&ss), len};
}

InetAddress peerAddress(int fd)
{
    sockaddr_storage ss{};
    socklen_t len = sizeof ss;
    ::getpeername(fd, reinterpret_cast<sockaddr *>(&ss), &len);
    return {reinterpret_cast<sockaddr *>(&ss), len};
}

bool isSelfConnect(int fd)
{
    const InetAddress l = localAddress(fd), p = peerAddress(fd);
    return l.port() == p.port() && l.ip() == p.ip();
}

void ignoreSigPipe()
{
    static const bool once = [] { std::signal(SIGPIPE, SIG_IGN); return true; }();
    (void)once;
}

} // namespace rs::sockets

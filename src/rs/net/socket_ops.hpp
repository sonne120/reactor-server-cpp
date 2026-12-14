#pragma once

#include "rs/core/unique_fd.hpp"
#include "rs/net/inet_address.hpp"

#include <cstddef>
#include <sys/types.h>

// Thin, errno-preserving wrappers. Every socket we create is non-blocking + close-on-exec.
namespace rs::sockets {

UniqueFd createNonBlocking(int family);
void bindOrThrow(int fd, const InetAddress &addr);
void listenOrThrow(int fd, int backlog = SOMAXCONN);
int accept(int listenFd, InetAddress *peer);               // -1 + errno, never blocks
int connect(int fd, const InetAddress &addr);              // 0 or -1 + errno (EINPROGRESS expected)
ssize_t send(int fd, const void *data, std::size_t n);      // never raises SIGPIPE
ssize_t sendv(int fd, const struct iovec *iov, int count);  // writev without SIGPIPE
void shutdownWrite(int fd);

void setReuseAddr(int fd, bool on);
void setReusePort(int fd, bool on);
void setTcpNoDelay(int fd, bool on);
void setKeepAlive(int fd, bool on);
void setSendBuffer(int fd, int bytes);
void setNoSigPipe(int fd);                                  // macOS: SO_NOSIGPIPE

int socketError(int fd);                                    // SO_ERROR
InetAddress localAddress(int fd);
InetAddress peerAddress(int fd);
bool isSelfConnect(int fd);                                 // TCP simultaneous-open to itself

void ignoreSigPipe();                                       // process-wide, once

} // namespace rs::sockets

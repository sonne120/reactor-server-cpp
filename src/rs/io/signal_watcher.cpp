#include "rs/io/signal_watcher.hpp"

#include "rs/core/error.hpp"
#include "rs/io/channel.hpp"

#include <atomic>
#include <csignal>
#include <fcntl.h>
#include <unistd.h>

namespace rs {
namespace {
std::atomic<int> g_writeFd{-1};

extern "C" void onSignal(int sig)
{
    const int saved = errno;
    const unsigned char b = static_cast<unsigned char>(sig);
    [[maybe_unused]] const ssize_t n = ::write(g_writeFd.load(), &b, 1);
    errno = saved;
}
} // namespace

SignalWatcher::SignalWatcher(EventLoop *loop, std::initializer_list<int> signals, std::function<void(int)> cb)
    : loop_(loop), cb_(std::move(cb))
{
    int p[2];
    if (::pipe(p) < 0) throwErrno("pipe");
    for (const int fd : p) {
        ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
        ::fcntl(fd, F_SETFD, FD_CLOEXEC);
    }
    read_.reset(p[0]);
    write_.reset(p[1]);
    g_writeFd = write_.get();

    struct sigaction sa{};
    sa.sa_handler = onSignal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    for (const int s : signals) ::sigaction(s, &sa, nullptr);

    channel_ = std::make_unique<Channel>(loop_, read_.get());
    channel_->onRead([this] { handleRead(); });
    channel_->enableReading();
}

SignalWatcher::~SignalWatcher()
{
    channel_->disableAll();
    channel_->remove();
    g_writeFd = -1;
}

void SignalWatcher::handleRead()
{
    unsigned char sigs[32];
    ssize_t n;
    while ((n = ::read(read_.get(), sigs, sizeof sigs)) > 0)
        for (ssize_t i = 0; i < n; ++i) cb_(sigs[i]);
}

} // namespace rs

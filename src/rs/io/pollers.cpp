// The three Poller strategies. Each one is small enough to compare side by side.
#include "rs/core/error.hpp"
#include "rs/core/unique_fd.hpp"
#include "rs/io/channel.hpp"
#include "rs/io/poller.hpp"

#include <fcntl.h>
#include <poll.h>
#include <stdexcept>
#include <unordered_map>

#if defined(__linux__)
#  include <sys/epoll.h>
#  define RS_HAVE_EPOLL 1
#endif
#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__) || defined(RS_USE_LIBKQUEUE)
#  include <sys/event.h>
#  include <sys/time.h>
#  define RS_HAVE_KQUEUE 1
#endif

namespace rs {
namespace {

enum State { kNew = -1, kAdded = 1, kDetached = 2 };

#if RS_HAVE_EPOLL
// Level-triggered: simpler to reason about, the server always drains to EAGAIN anyway.
class EpollPoller final : public Poller {
public:
    EpollPoller() : epfd_(::epoll_create1(EPOLL_CLOEXEC)), events_(64)
    {
        if (!epfd_) throwErrno("epoll_create1");
    }
    const char *name() const noexcept override { return "epoll"; }

    void poll(int timeoutMs, std::vector<Channel *> &active) override
    {
        const int n = ::epoll_wait(epfd_.get(), events_.data(), int(events_.size()), timeoutMs);
        if (n < 0) {
            if (errno == EINTR) return;
            throwErrno("epoll_wait");
        }
        for (int i = 0; i < n; ++i) {
            auto *ch = static_cast<Channel *>(events_[std::size_t(i)].data.ptr);
            const std::uint32_t e = events_[std::size_t(i)].events;
            std::uint32_t r = 0;
            if (e & (EPOLLIN | EPOLLPRI | EPOLLRDHUP)) r |= ev::Readable;
            if (e & EPOLLOUT) r |= ev::Writable;
            if (e & EPOLLERR) r |= ev::Error;
            if (e & EPOLLHUP) r |= ev::Hangup;
            ch->setReady(r);
            active.push_back(ch);
        }
        if (std::size_t(n) == events_.size()) events_.resize(events_.size() * 2);
    }

    void update(Channel *ch) override
    {
        const int st = ch->pollerState();
        if (st == kNew || st == kDetached) {
            if (st == kNew) channels_[ch->fd()] = ch;
            ch->setPollerState(kAdded);
            ctl(EPOLL_CTL_ADD, ch);
        } else if (ch->isNoneEvent()) {
            ctl(EPOLL_CTL_DEL, ch);              // keep the map entry, just stop watching
            ch->setPollerState(kDetached);
        } else {
            ctl(EPOLL_CTL_MOD, ch);
        }
    }

    void remove(Channel *ch) override
    {
        if (ch->pollerState() == kAdded) ctl(EPOLL_CTL_DEL, ch);
        channels_.erase(ch->fd());
        ch->setPollerState(kNew);
    }

    bool has(const Channel *ch) const override
    {
        const auto it = channels_.find(ch->fd());
        return it != channels_.end() && it->second == ch;
    }

private:
    void ctl(int op, Channel *ch)
    {
        epoll_event e{};
        if (ch->interest() & ev::Readable) e.events |= EPOLLIN | EPOLLPRI | EPOLLRDHUP;
        if (ch->interest() & ev::Writable) e.events |= EPOLLOUT;
        e.data.ptr = ch;
        if (::epoll_ctl(epfd_.get(), op, ch->fd(), &e) < 0 && !(op == EPOLL_CTL_DEL && errno == ENOENT))
            throwErrno("epoll_ctl");
    }

    UniqueFd epfd_;
    std::vector<epoll_event> events_;
    std::unordered_map<int, Channel *> channels_;
};
#endif

#if RS_HAVE_KQUEUE
// kqueue has one filter per direction, so interest changes become EV_ADD/EV_DELETE deltas.
class KqueuePoller final : public Poller {
public:
    KqueuePoller() : kq_(::kqueue()), events_(64)
    {
        if (!kq_) throwErrno("kqueue");
        ::fcntl(kq_.get(), F_SETFD, FD_CLOEXEC);
    }
    const char *name() const noexcept override { return "kqueue"; }

    void poll(int timeoutMs, std::vector<Channel *> &active) override
    {
        timespec ts{timeoutMs / 1000, long(timeoutMs % 1000) * 1'000'000L};
        const int n = ::kevent(kq_.get(), nullptr, 0, events_.data(), int(events_.size()), timeoutMs < 0 ? nullptr : &ts);
        if (n < 0) {
            if (errno == EINTR) return;
            throwErrno("kevent");
        }
        // Read and write readiness arrive as separate kevents: merge them per channel.
        const std::size_t first = active.size();
        for (int i = 0; i < n; ++i) {
            const struct kevent &k = events_[std::size_t(i)];
            auto *ch = static_cast<Channel *>(k.udata);
            std::uint32_t r = 0;
            if (k.filter == EVFILT_READ) r |= ev::Readable;
            if (k.filter == EVFILT_WRITE) r |= ev::Writable;
            if (k.flags & EV_ERROR) r |= ev::Error;
            if ((k.flags & EV_EOF) && k.filter == EVFILT_WRITE) r |= ev::Hangup;
            bool merged = false;
            for (std::size_t j = first; j < active.size(); ++j)
                if (active[j] == ch) { pending_[ch] |= r; merged = true; break; }
            if (!merged) { pending_[ch] = r; active.push_back(ch); }
        }
        for (std::size_t j = first; j < active.size(); ++j) active[j]->setReady(pending_[active[j]]);
        pending_.clear();
        if (std::size_t(n) == events_.size()) events_.resize(events_.size() * 2);
    }

    void update(Channel *ch) override
    {
        const auto it = registered_.find(ch->fd());
        apply(ch, ch->interest(), it == registered_.end() ? ev::None : it->second);   // throws before any bookkeeping
        registered_[ch->fd()] = ch->interest();
        channels_[ch->fd()] = ch;
        ch->setPollerState(kAdded);
    }

    void remove(Channel *ch) override
    {
        apply(ch, ev::None, registered_[ch->fd()]);
        registered_.erase(ch->fd());
        channels_.erase(ch->fd());
        ch->setPollerState(kNew);
    }

    bool has(const Channel *ch) const override
    {
        const auto it = channels_.find(ch->fd());
        return it != channels_.end() && it->second == ch;
    }

private:
    void apply(Channel *ch, std::uint32_t want, std::uint32_t had)
    {
        struct kevent changes[2];
        int n = 0;
        auto delta = [&](std::uint32_t bit, short filter) {
            if ((want & bit) && !(had & bit)) EV_SET(&changes[n++], ch->fd(), filter, EV_ADD, 0, 0, ch);
            if (!(want & bit) && (had & bit)) EV_SET(&changes[n++], ch->fd(), filter, EV_DELETE, 0, 0, ch);
        };
        delta(ev::Readable, EVFILT_READ);
        delta(ev::Writable, EVFILT_WRITE);
        if (n > 0 && ::kevent(kq_.get(), changes, n, nullptr, 0, nullptr) < 0 && errno != ENOENT && errno != EBADF)
            throwErrno("kevent(change)");
    }

    UniqueFd kq_;
    std::vector<struct kevent> events_;
    std::unordered_map<int, Channel *> channels_;
    std::unordered_map<int, std::uint32_t> registered_;
    std::unordered_map<Channel *, std::uint32_t> pending_;
};
#endif

// Portable fallback: O(n) per call, but works everywhere and is easy to test against.
class PollPoller final : public Poller {
public:
    const char *name() const noexcept override { return "poll"; }

    void poll(int timeoutMs, std::vector<Channel *> &active) override
    {
        const int n = ::poll(fds_.data(), nfds_t(fds_.size()), timeoutMs);
        if (n < 0) {
            if (errno == EINTR) return;
            throwErrno("poll");
        }
        int left = n;
        for (std::size_t i = 0; i < fds_.size() && left > 0; ++i) {
            const short re = fds_[i].revents;
            if (re == 0) continue;
            --left;
            std::uint32_t r = 0;
            if (re & (POLLIN | POLLPRI)) r |= ev::Readable;
            if (re & POLLOUT) r |= ev::Writable;
            if (re & (POLLERR | POLLNVAL)) r |= ev::Error;
            if (re & POLLHUP) r |= ev::Hangup;
            Channel *ch = owners_[i];
            ch->setReady(r);
            active.push_back(ch);
        }
    }

    void update(Channel *ch) override
    {
        short e = 0;
        if (ch->interest() & ev::Readable) e |= POLLIN | POLLPRI;
        if (ch->interest() & ev::Writable) e |= POLLOUT;
        if (ch->pollerState() == kNew) {
            ch->setPollerState(int(fds_.size()));        // state = index into fds_
            fds_.push_back({ch->isNoneEvent() ? -ch->fd() - 1 : ch->fd(), e, 0});
            owners_.push_back(ch);
            return;
        }
        pollfd &p = fds_[std::size_t(ch->pollerState())];
        p.events = e;
        p.revents = 0;
        p.fd = ch->isNoneEvent() ? -ch->fd() - 1 : ch->fd();   // negative fd: poll() ignores it
    }

    void remove(Channel *ch) override
    {
        const auto idx = std::size_t(ch->pollerState());
        const std::size_t last = fds_.size() - 1;
        if (idx != last) {                                // swap-with-last keeps removal O(1)
            fds_[idx] = fds_[last];
            owners_[idx] = owners_[last];
            owners_[idx]->setPollerState(int(idx));
        }
        fds_.pop_back();
        owners_.pop_back();
        ch->setPollerState(kNew);
    }

    bool has(const Channel *ch) const override
    {
        const int s = ch->pollerState();
        return s >= 0 && std::size_t(s) < owners_.size() && owners_[std::size_t(s)] == ch;
    }

private:
    std::vector<pollfd> fds_;
    std::vector<Channel *> owners_;
};

} // namespace

std::unique_ptr<Poller> Poller::create(PollerKind kind)
{
    if (kind == PollerKind::Auto) kind = available().front();
    switch (kind) {
#if RS_HAVE_EPOLL
    case PollerKind::Epoll: return std::make_unique<EpollPoller>();
#endif
#if RS_HAVE_KQUEUE
    case PollerKind::Kqueue: return std::make_unique<KqueuePoller>();
#endif
    case PollerKind::Poll: return std::make_unique<PollPoller>();
    default: throw std::invalid_argument(std::string("poller not available: ") + name(kind));
    }
}

std::vector<PollerKind> Poller::available()
{
    std::vector<PollerKind> v;
#if RS_HAVE_EPOLL
    v.push_back(PollerKind::Epoll);
#endif
#if RS_HAVE_KQUEUE
    v.push_back(PollerKind::Kqueue);
#endif
    v.push_back(PollerKind::Poll);
    return v;
}

const char *Poller::name(PollerKind k) noexcept
{
    switch (k) {
    case PollerKind::Auto: return "auto";
    case PollerKind::Epoll: return "epoll";
    case PollerKind::Kqueue: return "kqueue";
    case PollerKind::Poll: return "poll";
    }
    return "?";
}

PollerKind Poller::parse(std::string_view n)
{
    if (n == "epoll") return PollerKind::Epoll;
    if (n == "kqueue") return PollerKind::Kqueue;
    if (n == "poll") return PollerKind::Poll;
    if (n == "auto" || n.empty()) return PollerKind::Auto;
    throw std::invalid_argument("unknown poller: " + std::string(n));
}

} // namespace rs

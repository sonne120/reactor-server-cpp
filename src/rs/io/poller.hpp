#pragma once

#include "rs/core/noncopyable.hpp"

#include <memory>
#include <string_view>
#include <vector>

namespace rs {

class Channel;

enum class PollerKind { Auto, Epoll, Kqueue, Poll };

// Strategy: the readiness-notification mechanism behind an EventLoop.
class Poller : NonCopyable {
public:
    virtual ~Poller() = default;
    virtual const char *name() const noexcept = 0;
    virtual void poll(int timeoutMs, std::vector<Channel *> &active) = 0;
    virtual void update(Channel *ch) = 0;
    virtual void remove(Channel *ch) = 0;
    virtual bool has(const Channel *ch) const = 0;

    // Factory Method: the best backend for this OS, or the one asked for.
    static std::unique_ptr<Poller> create(PollerKind kind = PollerKind::Auto);
    static std::vector<PollerKind> available();
    static const char *name(PollerKind kind) noexcept;
    static PollerKind parse(std::string_view name);
};

} // namespace rs

#pragma once

#include <cstddef>
#include <cstdint>

namespace rs {

// What to do with a slow subscriber.
class BackpressurePolicy {
public:
    enum class Decision { Send, Drop, Disconnect };
    virtual ~BackpressurePolicy() = default;
    // `consecutiveDrops`: drops since the last send.
    virtual Decision decide(std::size_t queuedBytes, std::size_t frameBytes, std::uint32_t consecutiveDrops) const = 0;
};

// Send below `soft`, else drop; disconnect after `maxDrops` in a row.
class DropThenDisconnect final : public BackpressurePolicy {
public:
    DropThenDisconnect(std::size_t soft, std::uint32_t maxDrops) : soft_(soft), maxDrops_(maxDrops) {}
    Decision decide(std::size_t queued, std::size_t frame, std::uint32_t drops) const override
    {
        if (queued + frame <= soft_) return Decision::Send;
        return drops + 1 >= maxDrops_ ? Decision::Disconnect : Decision::Drop;
    }

private:
    std::size_t soft_;
    std::uint32_t maxDrops_;
};

// Never drops. Trusted peers only.
class Unbounded final : public BackpressurePolicy {
public:
    Decision decide(std::size_t, std::size_t, std::uint32_t) const override { return Decision::Send; }
};

} // namespace rs

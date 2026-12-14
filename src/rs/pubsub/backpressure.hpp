#pragma once

#include <cstddef>
#include <cstdint>

namespace rs {

// Strategy: what to do when a subscriber reads slower than we publish.
class BackpressurePolicy {
public:
    enum class Decision { Send, Drop, Disconnect };
    virtual ~BackpressurePolicy() = default;
    // `consecutiveDrops`: frames already dropped for this subscriber since its last successful send.
    virtual Decision decide(std::size_t queuedBytes, std::size_t frameBytes, std::uint32_t consecutiveDrops) const = 0;
};

// Queue below `soft`: send. Above: drop the frame (the client sees a gap in `seq`).
// A subscriber that misses `maxDrops` frames in a row is not catching up:
// disconnect it and free its memory.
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

// Never drops: memory grows until the OS pushes back. Only for trusted, fast peers.
class Unbounded final : public BackpressurePolicy {
public:
    Decision decide(std::size_t, std::size_t, std::uint32_t) const override { return Decision::Send; }
};

} // namespace rs

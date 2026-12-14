#pragma once

#include "rs/core/noncopyable.hpp"
#include "rs/net/callbacks.hpp"
#include "rs/pubsub/backpressure.hpp"
#include "rs/pubsub/metrics.hpp"

#include <atomic>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace rs {

class EventLoop;
class TcpConnection;

// Mediator between publishers and subscribers (Observer at topic granularity).
//
// Sharded by I/O loop: each loop owns the subscription tables of its own connections,
// so subscribe/deliver never take a lock. publish() encodes the frame once and posts
// one delivery task per loop:
//
//   publish(topic) --encode once--> shared frame --post--> loop 1: subscribers on loop 1
//                                               \--post--> loop 2: subscribers on loop 2
class Broker : NonCopyable {
public:
    Broker(const std::vector<EventLoop *> &loops, std::shared_ptr<const BackpressurePolicy> policy, Metrics &metrics);

    // Connection's own loop thread.
    bool subscribe(const TcpConnectionPtr &conn, const std::string &pattern);
    bool unsubscribe(const TcpConnectionPtr &conn, const std::string &pattern);
    void unsubscribeAll(const TcpConnectionPtr &conn);

    // Any thread. Returns the sequence number assigned to the message.
    std::uint64_t publish(std::string_view topic, std::string_view payload);

    std::size_t subscriptions() const noexcept { return subscriptions_.load(std::memory_order_relaxed); }

private:
    struct Subscriber {
        std::weak_ptr<TcpConnection> conn;
        std::uint32_t drops = 0;
    };
    using Subscribers = std::unordered_map<const TcpConnection *, Subscriber>;
    struct Shard {
        EventLoop *loop;
        std::unordered_map<std::string, Subscribers> exact;
        std::unordered_map<std::string, Subscribers> patterns;
    };

    Shard &shardOf(const TcpConnectionPtr &conn);
    void deliver(Shard &shard, const std::string &topic, const std::shared_ptr<const std::string> &frame);
    void sendTo(Subscribers &subs, const std::shared_ptr<const std::string> &frame);

    std::vector<std::unique_ptr<Shard>> shards_;
    std::unordered_map<const EventLoop *, Shard *> byLoop_;     // read-only after construction
    std::shared_ptr<const BackpressurePolicy> policy_;
    Metrics &metrics_;
    std::atomic<std::uint64_t> seq_{0};
    std::atomic<std::size_t> subscriptions_{0};
};

} // namespace rs

#include "rs/pubsub/broker.hpp"

#include "rs/core/log.hpp"
#include "rs/io/event_loop.hpp"
#include "rs/net/tcp_connection.hpp"
#include "rs/proto/frame_codec.hpp"
#include "rs/proto/messages.hpp"
#include "rs/pubsub/topic.hpp"

#include <chrono>
#include <stdexcept>

namespace rs {

Broker::Broker(const std::vector<EventLoop *> &loops, std::shared_ptr<const BackpressurePolicy> policy, Metrics &m)
    : policy_(std::move(policy)), metrics_(m)
{
    for (EventLoop *l : loops) {
        shards_.push_back(std::make_unique<Shard>(Shard{l, {}, {}}));
        byLoop_[l] = shards_.back().get();
    }
}

Broker::Shard &Broker::shardOf(const TcpConnectionPtr &conn)
{
    conn->loop()->assertInLoopThread();
    const auto it = byLoop_.find(conn->loop());
    if (it == byLoop_.end()) throw std::logic_error("connection loop not known to the broker");
    return *it->second;
}

bool Broker::subscribe(const TcpConnectionPtr &conn, const std::string &pattern)
{
    Shard &s = shardOf(conn);
    auto &table = topic::isPattern(pattern) ? s.patterns : s.exact;
    const bool added = table[pattern].emplace(conn.get(), Subscriber{conn, 0}).second;
    if (added) subscriptions_.fetch_add(1, std::memory_order_relaxed);
    return added;
}

bool Broker::unsubscribe(const TcpConnectionPtr &conn, const std::string &pattern)
{
    Shard &s = shardOf(conn);
    auto &table = topic::isPattern(pattern) ? s.patterns : s.exact;
    const auto it = table.find(pattern);
    if (it == table.end() || it->second.erase(conn.get()) == 0) return false;
    if (it->second.empty()) table.erase(it);
    subscriptions_.fetch_sub(1, std::memory_order_relaxed);
    return true;
}

void Broker::unsubscribeAll(const TcpConnectionPtr &conn)
{
    Shard &s = shardOf(conn);
    for (auto *table : {&s.exact, &s.patterns}) {
        for (auto it = table->begin(); it != table->end();) {
            if (it->second.erase(conn.get())) subscriptions_.fetch_sub(1, std::memory_order_relaxed);
            it = it->second.empty() ? table->erase(it) : std::next(it);
        }
    }
}

std::uint64_t Broker::publish(std::string_view topicName, std::string_view payload)
{
    using namespace std::chrono;
    const std::uint64_t seq = seq_.fetch_add(1, std::memory_order_relaxed) + 1;
    const auto ts = duration_cast<microseconds>(system_clock::now().time_since_epoch()).count();
    auto frame = std::make_shared<const std::string>(frame::encode(msg::data(topicName, seq, ts, payload)));
    metrics_.published.fetch_add(1, std::memory_order_relaxed);

    for (auto &shard : shards_) {
        Shard *s = shard.get();
        s->loop->runInLoop([this, s, t = std::string(topicName), frame] { deliver(*s, t, frame); });
    }
    return seq;
}

void Broker::deliver(Shard &s, const std::string &topicName, const std::shared_ptr<const std::string> &frame)
{
    if (const auto it = s.exact.find(topicName); it != s.exact.end()) sendTo(it->second, frame);
    for (auto &[pattern, subs] : s.patterns)
        if (topic::matches(pattern, topicName)) sendTo(subs, frame);
}

void Broker::sendTo(Subscribers &subs, const std::shared_ptr<const std::string> &frame)
{
    for (auto it = subs.begin(); it != subs.end();) {
        Subscriber &sub = it->second;
        const TcpConnectionPtr conn = sub.conn.lock();
        if (!conn || !conn->connected()) {         // lazily drop subscribers that went away
            it = subs.erase(it);
            subscriptions_.fetch_sub(1, std::memory_order_relaxed);
            continue;
        }
        switch (policy_->decide(conn->queuedBytes(), frame->size(), sub.drops)) {
        case BackpressurePolicy::Decision::Send:
            sub.drops = 0;
            conn->send(frame);
            metrics_.delivered.fetch_add(1, std::memory_order_relaxed);
            break;
        case BackpressurePolicy::Decision::Drop:
            ++sub.drops;
            metrics_.dropped.fetch_add(1, std::memory_order_relaxed);
            break;
        case BackpressurePolicy::Decision::Disconnect:
            log::warn(conn->name(), ": slow consumer (", sub.drops + 1, " frames missed in a row, ",
                      conn->queuedBytes(), " bytes queued), disconnecting");
            metrics_.slowDisconnects.fetch_add(1, std::memory_order_relaxed);
            conn->forceClose();
            break;
        }
        ++it;
    }
}

} // namespace rs

#pragma once

#include "rs/auth/jwt.hpp"
#include "rs/core/noncopyable.hpp"
#include "rs/net/inet_address.hpp"
#include "rs/net/tcp_server.hpp"
#include "rs/pubsub/broker.hpp"
#include "rs/pubsub/metrics.hpp"
#include "rs/server/handlers.hpp"

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <unordered_map>

namespace rs {

// Facade: wires TcpServer (transport), the handler chain (protocol, auth),
// Broker (pub/sub) and per-loop housekeeping (timeouts) behind one class.
class BrokerServer : NonCopyable {
public:
    struct Config {
        InetAddress listen = InetAddress::parse("127.0.0.1", 9555);
        std::string name = "rs-broker";
        std::size_t ioThreads = 2;
        PollerKind poller = PollerKind::Auto;
        std::optional<jwt::Verifier::Options> auth;          // nullopt: open server
        std::chrono::milliseconds authTimeout{5'000};
        std::chrono::milliseconds idleTimeout{60'000};
        std::size_t maxFrame = 64 * 1024;                    // inbound, per frame
        std::size_t softLimit = 1u << 20;                    // backpressure: start dropping
        std::uint32_t maxConsecutiveDrops = 1000;            // backpressure: then disconnect
        std::size_t maxConnections = 10'000;
        std::size_t maxSubscriptions = 64;
        double ratePerSec = 200, burst = 400;
        int maxViolations = 20;
    };

    // Builder: readable configuration with defaults, validated in build().
    class Builder {
    public:
        Builder &listen(const std::string &ip, std::uint16_t port) { c_.listen = InetAddress::parse(ip, port); return *this; }
        Builder &ioThreads(std::size_t n) { c_.ioThreads = n; return *this; }
        Builder &poller(PollerKind k) { c_.poller = k; return *this; }
        Builder &jwt(std::string secret, std::string issuer, std::string audience)
        {
            c_.auth = jwt::Verifier::Options{std::move(secret), std::move(issuer), std::move(audience)};
            return *this;
        }
        Builder &authTimeout(std::chrono::milliseconds v) { c_.authTimeout = v; return *this; }
        Builder &idleTimeout(std::chrono::milliseconds v) { c_.idleTimeout = v; return *this; }
        Builder &backpressure(std::size_t soft, std::uint32_t maxDrops)
        {
            c_.softLimit = soft;
            c_.maxConsecutiveDrops = maxDrops;
            return *this;
        }
        Builder &rateLimit(double perSec, double burst) { c_.ratePerSec = perSec; c_.burst = burst; return *this; }
        Builder &maxConnections(std::size_t n) { c_.maxConnections = n; return *this; }
        Config build() const;

    private:
        Config c_;
    };

    BrokerServer(EventLoop *base, Config config);
    ~BrokerServer();

    void start();
    // Graceful: stop accepting, tell clients "bye", flush, close; then `done` on the base loop.
    void shutdown(std::chrono::milliseconds grace, std::function<void()> done);

    std::uint64_t publish(std::string_view topic, std::string_view payload) { return broker_->publish(topic, payload); }

    InetAddress address() const { return server_.listenAddress(); }
    const Config &config() const noexcept { return config_; }
    Metrics &metrics() noexcept { return metrics_; }
    Broker &broker() noexcept { return *broker_; }
    std::size_t connections() const noexcept { return server_.connectionCount(); }

private:
    struct LoopState {
        std::unordered_map<const TcpConnection *, std::weak_ptr<TcpConnection>> sessions;
        TimerId sweepTimer;
    };

    void onConnection(const TcpConnectionPtr &conn);
    void onMessage(const TcpConnectionPtr &conn, Buffer &in);
    void sweep(LoopState &state);
    void forEachLoopAndWait(const std::function<void(EventLoop *, LoopState &)> &fn);

    EventLoop *base_;
    Config config_;
    Metrics metrics_;
    std::unique_ptr<Broker> broker_;
    std::unique_ptr<jwt::Verifier> verifier_;
    CommandRegistry commands_;
    std::unique_ptr<Handler> chain_;
    std::unordered_map<const EventLoop *, std::unique_ptr<LoopState>> loops_;
    bool started_ = false;
    // Declared last, destroyed first: closing connections calls back into the members above.
    TcpServer server_;
};

} // namespace rs

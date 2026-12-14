// rs-server: pub/sub broker on a multi-reactor TCP server.
//
//   rs-server [--bind 127.0.0.1] [--port 9555] [--threads 2] [--poller auto|epoll|kqueue|poll]
//             [--demo-feed 50] [--log debug]
//   rs-server token --sub alice [--scope broker:subscribe ...] [--ttl 3600]
//
// Auth is enabled when RS_JWT_SECRET is set (>= 16 bytes).
#include "args.hpp"

#include "rs/auth/jwt.hpp"
#include "rs/core/log.hpp"
#include "rs/io/event_loop.hpp"
#include "rs/io/signal_watcher.hpp"
#include "rs/server/broker_server.hpp"

#include <csignal>
#include <cstdio>
#include <random>

namespace {
constexpr const char *kIssuer = "rs-server";
constexpr const char *kAudience = "rs-broker";

int mintToken(const Args &a, const std::string &secret)
{
    if (secret.size() < 16) {
        std::fprintf(stderr, "set RS_JWT_SECRET (>= 16 bytes)\n");
        return 1;
    }
    rs::jwt::TokenBuilder b;
    b.subject(a.get("--sub", "anonymous")).issuer(kIssuer).audience(kAudience).ttl(std::chrono::seconds(a.num("--ttl", 3600)));
    auto scopes = a.all("--scope");
    if (scopes.empty()) scopes = {"broker:subscribe"};
    for (auto &s : scopes) b.scope(s);
    std::puts(b.sign(secret).c_str());
    return 0;
}

// Demo publisher: random-walk prices on ticks.<SYMBOL>.
void startDemoFeed(rs::EventLoop &loop, rs::BrokerServer &server, long perSecond)
{
    struct Feed {
        std::mt19937 rng{42};
        std::vector<std::pair<std::string, double>> symbols{{"AAPL", 190}, {"MSFT", 410}, {"NVDA", 120}, {"TSLA", 250}};
    };
    auto feed = std::make_shared<Feed>();
    const auto interval = std::chrono::microseconds(1'000'000 / std::max(1L, perSecond));
    loop.runEvery(interval, [&server, feed] {
        std::normal_distribution<double> step(0.0, 0.05);
        auto &[sym, px] = feed->symbols[feed->rng() % feed->symbols.size()];
        px = std::max(1.0, px + step(feed->rng));
        char buf[64];
        std::snprintf(buf, sizeof buf, "{\"px\":%.2f}", px);
        server.publish("ticks." + sym, buf);
    });
}
} // namespace

int main(int argc, char **argv)
{
    const Args a(argc, argv);
    rs::log::setLevel(rs::log::parseLevel(a.get("--log", "info")));
    const std::string secret = envOr("RS_JWT_SECRET");

    if (a.positional(0) == "token") return mintToken(a, secret);

    try {
        rs::EventLoop loop(rs::Poller::parse(a.get("--poller", "auto")));
        rs::BrokerServer::Builder builder;
        builder.listen(a.get("--bind", "127.0.0.1"), std::uint16_t(a.num("--port", 9555)))
            .ioThreads(std::size_t(a.num("--threads", 2)))
            .poller(rs::Poller::parse(a.get("--poller", "auto")));
        if (!secret.empty()) builder.jwt(secret, kIssuer, kAudience);
        else rs::log::warn("RS_JWT_SECRET not set: authentication disabled");

        rs::BrokerServer server(&loop, builder.build());
        server.start();
        if (const long rate = a.num("--demo-feed", 0); rate > 0) startDemoFeed(loop, server, rate);

        rs::SignalWatcher signals(&loop, {SIGINT, SIGTERM}, [&](int sig) {
            rs::log::info("signal ", sig, ": graceful shutdown");
            server.shutdown(std::chrono::milliseconds(500), [&loop] { loop.quit(); });
        });
        loop.loop();
        rs::log::info("bye: ", server.metrics().toJson());
    } catch (const std::exception &e) {
        rs::log::error("fatal: ", e.what());
        return 1;
    }
    return 0;
}

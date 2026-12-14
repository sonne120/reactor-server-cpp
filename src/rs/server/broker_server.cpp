#include "rs/server/broker_server.hpp"

#include "rs/core/log.hpp"
#include "rs/io/event_loop.hpp"
#include "rs/net/tcp_connection.hpp"
#include "rs/proto/frame_codec.hpp"

#include <future>
#include <stdexcept>

namespace rs {

BrokerServer::Config BrokerServer::Builder::build() const
{
    if (c_.softLimit < 4096 || c_.maxConsecutiveDrops == 0) throw std::invalid_argument("backpressure limits too small");
    if (c_.auth && c_.auth->key.size() < 16) throw std::invalid_argument("JWT secret must be at least 16 bytes");
    if (c_.ratePerSec <= 0 || c_.burst < 1) throw std::invalid_argument("rate limit must be positive");
    return c_;
}

BrokerServer::BrokerServer(EventLoop *base, Config config)
    : base_(base), config_(std::move(config)), commands_(CommandRegistry::withDefaults()),
      server_(base, config_.listen, config_.name,
              TcpServer::Options{config_.ioThreads, config_.poller, false, config_.maxConnections, true,
                                 config_.maxFrame + frame::kHeader + 4096})
{
    if (config_.auth) verifier_ = std::make_unique<jwt::Verifier>(*config_.auth);

    auto chain = std::make_unique<RateLimitHandler>(config_.maxViolations);
    chain->setNext(std::make_unique<AuthenticationHandler>(verifier_.get()))
        .setNext(std::make_unique<AuthorizationHandler>(commands_, verifier_ != nullptr))
        .setNext(std::make_unique<DispatchHandler>(commands_));
    chain_ = std::move(chain);

    server_.setConnectionCallback([this](const TcpConnectionPtr &c) { onConnection(c); });
    server_.setMessageCallback([this](const TcpConnectionPtr &c, Buffer &in) { onMessage(c, in); });
}

BrokerServer::~BrokerServer()
{
    if (started_)
        forEachLoopAndWait([](EventLoop *loop, LoopState &st) { loop->cancel(st.sweepTimer); });
}

void BrokerServer::start()
{
    base_->assertInLoopThread();
    if (std::exchange(started_, true)) return;
    server_.start();                                      // starts the I/O threads
    const auto loops = server_.ioLoops();
    broker_ = std::make_unique<Broker>(
        loops, std::make_shared<DropThenDisconnect>(config_.softLimit, config_.maxConsecutiveDrops), metrics_);
    for (EventLoop *l : loops) loops_[l] = std::make_unique<LoopState>();
    forEachLoopAndWait([this](EventLoop *loop, LoopState &st) {
        st.sweepTimer = loop->runEvery(std::chrono::milliseconds(250), [this, &st] { sweep(st); });
    });
    log::info(config_.name, ": auth ", verifier_ ? "JWT HS256" : "disabled", ", backpressure: drop above ",
              config_.softLimit, " bytes queued, disconnect after ", config_.maxConsecutiveDrops, " drops in a row");
}

void BrokerServer::forEachLoopAndWait(const std::function<void(EventLoop *, LoopState &)> &fn)
{
    std::vector<std::future<void>> done;
    for (auto &[loopPtr, state] : loops_) {
        auto *loop = const_cast<EventLoop *>(loopPtr);
        if (loop->isInLoopThread()) {
            fn(loop, *state);
            continue;
        }
        auto p = std::make_shared<std::promise<void>>();
        done.push_back(p->get_future());
        loop->queueInLoop([fn, loop, st = state.get(), p] {
            fn(loop, *st);
            p->set_value();
        });
    }
    for (auto &f : done) f.wait();
}

void BrokerServer::onConnection(const TcpConnectionPtr &conn)
{
    LoopState &st = *loops_.at(conn->loop());
    if (conn->connected()) {
        metrics_.accepted.fetch_add(1, std::memory_order_relaxed);
        metrics_.active.fetch_add(1, std::memory_order_relaxed);
        conn->context() = std::make_shared<Session>(conn, config_.ratePerSec, config_.burst);
        st.sessions[conn.get()] = conn;
        conn->setHighWaterMark(config_.softLimit, [](const TcpConnectionPtr &c, std::size_t q) {
            log::debug(c->name(), ": output queue above soft limit (", q, " bytes)");
        });
        conn->send(frame::encode(msg::hello(config_.name, verifier_ != nullptr)));
        log::info(conn->name(), ": connected from ", conn->peer().toString());
    } else {
        metrics_.active.fetch_sub(1, std::memory_order_relaxed);
        st.sessions.erase(conn.get());
        broker_->unsubscribeAll(conn);
        log::info(conn->name(), ": disconnected");
    }
}

void BrokerServer::onMessage(const TcpConnectionPtr &conn, Buffer &in)
{
    const auto session = std::any_cast<SessionPtr>(conn->context());
    for (;;) {
        frame::Decoded d = frame::decode(in, config_.maxFrame);
        if (d.status == frame::Status::NeedMore) return;
        if (d.status == frame::Status::TooLarge) {
            log::warn(conn->name(), ": frame above ", config_.maxFrame, " bytes, closing");
            session->reply(msg::error("frame_too_large", "max " + std::to_string(config_.maxFrame)));
            conn->shutdown();
            in.retrieveAll();
            return;
        }
        session->lastActivity = Session::Clock::now();
        RequestContext ctx{*this, conn, *session, msg::parseCommand(d.payload)};
        chain_->handle(ctx);
        if (!conn->connected()) return;
    }
}

void BrokerServer::sweep(LoopState &st)
{
    // One periodic pass per loop instead of one timer per connection.
    const auto now = Session::Clock::now();
    for (auto it = st.sessions.begin(); it != st.sessions.end();) {
        const TcpConnectionPtr conn = it->second.lock();
        ++it;
        if (!conn || !conn->connected()) continue;
        const auto &s = *std::any_cast<SessionPtr>(conn->context());
        if (verifier_ && !s.authenticated && now - s.connectedAt > config_.authTimeout) {
            metrics_.timeouts.fetch_add(1, std::memory_order_relaxed);
            s.reply(msg::error("auth_timeout", "no AUTH received"));
            conn->shutdown();
        } else if (now - s.lastActivity > config_.idleTimeout) {
            metrics_.timeouts.fetch_add(1, std::memory_order_relaxed);
            s.reply(msg::bye("idle timeout"));
            conn->shutdown();
        }
    }
}

void BrokerServer::shutdown(std::chrono::milliseconds grace, std::function<void()> done)
{
    base_->assertInLoopThread();
    log::info(config_.name, ": shutting down (", server_.connectionCount(), " connections)");
    forEachLoopAndWait([](EventLoop *, LoopState &st) {
        for (auto &[_, weak] : st.sessions)
            if (const auto c = weak.lock()) {
                c->send(frame::encode(msg::bye("server shutdown")));
                c->shutdown();
            }
    });
    base_->runAfter(grace, std::move(done));
}

} // namespace rs

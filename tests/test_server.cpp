// End-to-end: a real BrokerServer on loopback, driven by plain blocking sockets.
#include "rs/auth/jwt.hpp"
#include "rs/io/event_loop.hpp"
#include "rs/net/socket_ops.hpp"
#include "rs/net/tcp_client.hpp"
#include "rs/net/tcp_connection.hpp"
#include "rs/proto/frame_codec.hpp"
#include "rs/server/broker_server.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <arpa/inet.h>
#include <condition_variable>
#include <future>
#include <mutex>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

using namespace rs;
using namespace std::chrono_literals;
using json = nlohmann::json;

namespace {
const std::string kSecret = "test-secret-0123456789";

// Runs a BrokerServer on its own thread (the base loop must own it).
class ServerThread {
public:
    explicit ServerThread(BrokerServer::Config cfg)
    {
        std::promise<std::uint16_t> port;
        auto fut = port.get_future();
        thread_ = std::thread([this, cfg = std::move(cfg), &port]() mutable {
            try {
                EventLoop loop;
                BrokerServer server(&loop, std::move(cfg));
                server.start();
                loop_ = &loop;
                server_ = &server;
                port.set_value(server.address().port());
                loop.loop();
                server_ = nullptr;
                std::unique_lock lock(m_);
                cv_.wait(lock, [this] { return released_; });   // stay alive until quit() returned
            } catch (...) {
                port.set_exception(std::current_exception());   // e.g. bind failure: report, don't terminate
            }
        });
        try {
            port_ = fut.get();
        } catch (...) {
            thread_.join();
            throw;
        }
    }
    ~ServerThread()
    {
        loop_->quit();
        {
            const std::lock_guard lock(m_);
            released_ = true;
        }
        cv_.notify_all();
        thread_.join();
    }
    std::uint16_t port() const { return port_; }
    BrokerServer &server() { return *server_; }
    EventLoop &loop() { return *loop_; }

private:
    std::mutex m_;
    std::condition_variable cv_;
    bool released_ = false;
    std::thread thread_;
    EventLoop *loop_ = nullptr;
    BrokerServer *server_ = nullptr;
    std::uint16_t port_ = 0;
};

class Client {
public:
    explicit Client(std::uint16_t port, int rcvbuf = 0)
    {
        fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        sockets::setNoSigPipe(fd_);
        if (rcvbuf) ::setsockopt(fd_, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof rcvbuf);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(port);
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (::connect(fd_, reinterpret_cast<sockaddr *>(&a), sizeof a) != 0) throw std::runtime_error("connect");
    }
    ~Client() { ::close(fd_); }

    void send(const std::string &cmd)
    {
        const std::string f = frame::encode(cmd);
        sockets::send(fd_, f.data(), f.size());   // no SIGPIPE on Linux or macOS
    }
    // Next JSON message; null on timeout, {"closed":true} on EOF.
    json next(std::chrono::milliseconds timeout = 2000ms)
    {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        for (;;) {
            auto d = frame::decode(in_, 16u << 20);
            if (d.status == frame::Status::Frame) return json::parse(d.payload);
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
            if (left <= 0ms) return nullptr;
            pollfd p{fd_, POLLIN, 0};
            if (::poll(&p, 1, int(left.count())) <= 0) return nullptr;
            const long n = in_.readFd(fd_);
            if (n <= 0) return json{{"closed", true}};
        }
    }
    json nextOfType(const std::string &type)
    {
        for (int i = 0; i < 100; ++i) {
            json j = next();
            if (j.is_null() || j.contains("closed") || j.value("type", "") == type) return j;
        }
        return nullptr;
    }
    bool closedWithin(std::chrono::milliseconds t)
    {
        const auto deadline = std::chrono::steady_clock::now() + t;
        while (std::chrono::steady_clock::now() < deadline) {
            const json j = next(50ms);
            if (j.is_object() && j.contains("closed")) return true;
        }
        return false;
    }

private:
    int fd_;
    Buffer in_;
};

BrokerServer::Builder base()
{
    BrokerServer::Builder b;
    b.listen("127.0.0.1", 0).ioThreads(2);
    return b;
}

std::string token(std::initializer_list<const char *> scopes, std::string issuer = "rs")
{
    jwt::TokenBuilder b;
    b.subject("tester").issuer(std::move(issuer)).audience("broker");
    for (const char *s : scopes) b.scope(s);
    return b.sign(kSecret);
}
} // namespace

TEST(Server, OpenServerPubSubAcrossIoThreads)
{
    ServerThread st(base().ioThreads(4).build());
    std::vector<std::unique_ptr<Client>> subs;
    for (int i = 0; i < 8; ++i) {                           // round-robin: 2 per I/O loop
        subs.push_back(std::make_unique<Client>(st.port()));
        EXPECT_EQ(subs.back()->next()["auth"], false);
        subs.back()->send(i % 2 ? "SUB ticks.*" : "SUB ticks.AAPL");
        EXPECT_EQ(subs.back()->next()["type"], "ok");
    }
    Client pub(st.port());
    pub.next();
    pub.send("PUB ticks.AAPL {\"px\":190}");
    EXPECT_EQ(pub.next()["cmd"], "PUB");
    pub.send("PUB ticks.MSFT 410");
    for (int i = 0; i < 8; ++i) {
        const json m = subs[std::size_t(i)]->nextOfType("msg");
        EXPECT_EQ(m["topic"], "ticks.AAPL");
        EXPECT_EQ(m["data"], "{\"px\":190}");
        if (i % 2) {
            EXPECT_EQ(subs[std::size_t(i)]->nextOfType("msg")["topic"], "ticks.MSFT");   // wildcard
        }
    }
    EXPECT_TRUE(subs[0]->next(200ms).is_null());           // exact subscriber did not get MSFT
}

TEST(Server, AuthenticationAndAuthorization)
{
    ServerThread st(base().jwt(kSecret, "rs", "broker").build());
    Client c(st.port());
    EXPECT_EQ(c.next()["auth"], true);

    c.send("SUB ticks.*");
    EXPECT_EQ(c.next()["code"], "unauthorized");           // must AUTH first
    c.send("PING");
    EXPECT_EQ(c.next()["type"], "pong");                    // PING is allowed before AUTH

    c.send("AUTH " + token({"broker:subscribe"}));
    EXPECT_EQ(c.next()["type"], "authenticated");
    c.send("SUB ticks.*");
    EXPECT_EQ(c.next()["type"], "ok");
    c.send("PUB ticks.X 1");
    const json denied = c.next();
    EXPECT_EQ(denied["code"], "forbidden");                 // authenticated, but no broker:publish
    c.send("STATS");
    EXPECT_EQ(c.next()["code"], "forbidden");
}

TEST(Server, BadTokenClosesConnection)
{
    ServerThread st(base().jwt(kSecret, "rs", "broker").build());
    Client c(st.port());
    c.next();
    c.send("AUTH " + token({"broker:subscribe"}, "someone-else"));
    const json e = c.next();
    EXPECT_EQ(e["code"], "unauthorized");
    EXPECT_EQ(e["message"], "wrong issuer");
    EXPECT_TRUE(c.closedWithin(2s));
}

TEST(Server, SilentClientIsDisconnectedAfterAuthTimeout)
{
    ServerThread st(base().jwt(kSecret, "rs", "broker").authTimeout(300ms).build());
    Client c(st.port());
    c.next();
    EXPECT_EQ(c.nextOfType("error")["code"], "auth_timeout");
    EXPECT_TRUE(c.closedWithin(2s));
}

TEST(Server, OversizedFrameIsRejected)
{
    ServerThread st(base().build());
    Client c(st.port());
    c.next();
    c.send("PUB big " + std::string(70'000, 'x'));         // default max 64 KiB
    EXPECT_EQ(c.next()["code"], "frame_too_large");
    EXPECT_TRUE(c.closedWithin(2s));
}

TEST(Server, RateLimitedClientGetsErrors)
{
    ServerThread st(base().rateLimit(10, 5).build());
    Client c(st.port());
    c.next();
    for (int i = 0; i < 20; ++i) c.send("PING");
    int pongs = 0, limited = 0;
    for (int i = 0; i < 20; ++i) {
        const json j = c.next();
        if (j["type"] == "pong") ++pongs;
        if (j.value("code", "") == "rate_limited") ++limited;
    }
    EXPECT_LE(pongs, 7);
    EXPECT_GE(limited, 13);
}

TEST(Server, SlowConsumerIsDroppedThenDisconnected)
{
    ServerThread st(base().backpressure(64 * 1024, 100).build());
    Client slow(st.port(), 4096);                          // tiny receive window, never reads
    slow.next();
    slow.send("SUB flood");
    slow.next();
    Client fast(st.port());
    fast.next();
    fast.send("SUB flood");
    fast.next();

    // Paced publishing: the fast client keeps up, the slow one's queue only grows
    // (8 MB total, well past the kernel socket buffers).
    const std::string payload(8000, 'p');
    int received = 0;
    for (int round = 0; round < 20; ++round) {
        for (int i = 0; i < 50; ++i) st.server().publish("flood", payload);
        for (int i = 0; i < 50; ++i)
            if (fast.nextOfType("msg").is_object()) ++received;
    }
    EXPECT_EQ(received, 1000);                             // the slow client did not hold back the fast one
    auto &m = st.server().metrics();
    EXPECT_GT(m.dropped.load(), 0u);
    EXPECT_EQ(m.slowDisconnects.load(), 1u);
    for (int i = 0; i < 100 && st.server().connections() != 1; ++i) std::this_thread::sleep_for(10ms);
    EXPECT_EQ(st.server().connections(), 1u);              // its memory is gone server-side
}

TEST(Server, GracefulShutdownSaysBye)
{
    ServerThread st(base().build());
    Client c(st.port());
    c.next();
    st.loop().runInLoop([&] { st.server().shutdown(100ms, [] {}); });
    EXPECT_EQ(c.next()["type"], "bye");
    EXPECT_TRUE(c.closedWithin(2s));
}

TEST(TcpClient, ReconnectsWhenServerAppearsLater)
{
    // Hold a bound but non-listening socket on the port: connects are refused, and
    // no other test can take the port until we hand it to the server.
    UniqueFd probe = sockets::createNonBlocking(AF_INET);
    sockets::setReuseAddr(probe.get(), true);
    sockets::bindOrThrow(probe.get(), InetAddress::parse("127.0.0.1", 0));
    const std::uint16_t port = sockets::localAddress(probe.get()).port();

    std::atomic<bool> connected{false};
    std::thread clientThread([&] {
        EventLoop loop;
        TcpClient::Options o;
        o.initialBackoff = 50ms;
        TcpClient client(&loop, InetAddress::parse("127.0.0.1", port), "reconnect-test", o);
        client.setConnectionCallback([&](const TcpConnectionPtr &c) {
            if (c->connected()) {
                connected = true;
                loop.quit();
            }
        });
        client.connect();
        loop.runAfter(5s, [&] { loop.quit(); });
        loop.loop();
    });

    std::this_thread::sleep_for(300ms);                    // a few refused attempts
    EXPECT_FALSE(connected);
    probe.reset();
    ServerThread st(base().listen("127.0.0.1", port).build());
    clientThread.join();
    EXPECT_TRUE(connected);
}

// rs-client: small subscriber/publisher with automatic reconnect.
//
//   rs-client [--host 127.0.0.1] [--port 9555] [--token JWT] [--sub ticks.*]... [--pub topic --msg text]
//
// Prints every server message (JSON, one per line). Token defaults to $RS_TOKEN.
#include "args.hpp"

#include "rs/core/log.hpp"
#include "rs/io/event_loop.hpp"
#include "rs/io/signal_watcher.hpp"
#include "rs/net/tcp_client.hpp"
#include "rs/net/tcp_connection.hpp"
#include "rs/proto/frame_codec.hpp"

#include <csignal>
#include <cstdio>

int main(int argc, char **argv)
{
    const Args a(argc, argv);
    rs::log::setLevel(rs::log::parseLevel(a.get("--log", "warn")));
    const std::string token = a.get("--token", envOr("RS_TOKEN"));
    const auto subs = a.all("--sub");
    const std::string pubTopic = a.get("--pub");

    try {
        rs::EventLoop loop;
        const auto addrs = rs::InetAddress::resolve(a.get("--host", "127.0.0.1"), std::uint16_t(a.num("--port", 9555)));
        rs::TcpClient client(&loop, addrs.front(), "rs-client");

        client.setConnectionCallback([&](const rs::TcpConnectionPtr &c) {
            if (!c->connected()) {
                std::fprintf(stderr, "-- disconnected\n");
                return;
            }
            std::fprintf(stderr, "-- connected to %s\n", c->peer().toString().c_str());
            // Pipelining: the server processes frames in order, no need to wait for replies.
            if (!token.empty()) c->send(rs::frame::encode("AUTH " + token));
            for (const auto &t : subs) c->send(rs::frame::encode("SUB " + t));
            if (!pubTopic.empty()) c->send(rs::frame::encode("PUB " + pubTopic + " " + a.get("--msg")));
        });

        client.setMessageCallback([](const rs::TcpConnectionPtr &c, rs::Buffer &in) {
            for (;;) {
                auto d = rs::frame::decode(in, 16u << 20);
                if (d.status == rs::frame::Status::NeedMore) return;
                if (d.status == rs::frame::Status::TooLarge) {
                    std::fprintf(stderr, "-- protocol error: frame too large\n");
                    c->forceClose();
                    return;
                }
                std::printf("%s\n", d.payload.c_str());
                std::fflush(stdout);
            }
        });

        // Keep-alive: the server closes idle connections.
        loop.runEvery(std::chrono::seconds(15), [&client] {
            if (const auto c = client.connection()) c->send(rs::frame::encode("PING"));
        });
        rs::SignalWatcher signals(&loop, {SIGINT, SIGTERM}, [&](int) {
            client.disconnect();
            loop.quit();
        });

        client.connect();
        loop.loop();
    } catch (const std::exception &e) {
        std::fprintf(stderr, "fatal: %s\n", e.what());
        return 1;
    }
    return 0;
}

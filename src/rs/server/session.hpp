#pragma once

#include "rs/auth/jwt.hpp"
#include "rs/net/tcp_connection.hpp"
#include "rs/proto/frame_codec.hpp"
#include "rs/proto/token_bucket.hpp"

#include <chrono>
#include <memory>
#include <set>
#include <string>

namespace rs {

// Per-connection protocol state, stored in TcpConnection::context(). Loop thread only.
struct Session {
    using Clock = std::chrono::steady_clock;

    Session(const TcpConnectionPtr &c, double rate, double burst)
        : conn(c), bucket(rate, burst), connectedAt(Clock::now()), lastActivity(connectedAt) {}

    void reply(std::string_view json) const
    {
        if (const auto c = conn.lock()) c->send(frame::encode(json));
    }

    std::weak_ptr<TcpConnection> conn;
    bool authenticated = false;
    jwt::Claims claims;
    std::set<std::string> subscriptions;
    TokenBucket bucket;
    Clock::time_point connectedAt;
    Clock::time_point lastActivity;
    int violations = 0;
};

using SessionPtr = std::shared_ptr<Session>;

} // namespace rs

#pragma once

#include "rs/proto/messages.hpp"
#include "rs/server/session.hpp"

#include <map>
#include <memory>
#include <string>
#include <string_view>

namespace rs {

class BrokerServer;

struct RequestContext {
    BrokerServer &server;
    const TcpConnectionPtr &conn;
    Session &session;
    msg::Command cmd;
};

// Command pattern: one object per verb, looked up by the dispatcher.
class Command {
public:
    virtual ~Command() = default;
    virtual std::string_view requiredScope() const { return {}; }   // empty: any authenticated client
    virtual void execute(RequestContext &ctx) const = 0;
};

class CommandRegistry {
public:
    static CommandRegistry withDefaults();
    void add(std::string verb, std::unique_ptr<Command> cmd) { cmds_[std::move(verb)] = std::move(cmd); }
    const Command *find(std::string_view verb) const;

private:
    std::map<std::string, std::unique_ptr<Command>, std::less<>> cmds_;
};

// Chain of Responsibility: every inbound frame walks the chain until a handler
// answers it or rejects it. Handlers are stateless (state lives in Session), so
// one chain is shared by all I/O threads.
//
//   frame -> RateLimit -> Authentication -> Authorization(scope) -> Dispatch(Command)
class Handler {
public:
    virtual ~Handler() = default;
    Handler &setNext(std::unique_ptr<Handler> next)
    {
        next_ = std::move(next);
        return *next_;
    }
    virtual void handle(RequestContext &ctx) const
    {
        if (next_) next_->handle(ctx);
    }

private:
    std::unique_ptr<Handler> next_;
};

class RateLimitHandler final : public Handler {
public:
    explicit RateLimitHandler(int maxViolations) : maxViolations_(maxViolations) {}
    void handle(RequestContext &ctx) const override;

private:
    int maxViolations_;
};

class AuthenticationHandler final : public Handler {
public:
    explicit AuthenticationHandler(const jwt::Verifier *verifier) : verifier_(verifier) {}
    void handle(RequestContext &ctx) const override;

private:
    const jwt::Verifier *verifier_;          // null: authentication disabled
};

class AuthorizationHandler final : public Handler {
public:
    AuthorizationHandler(const CommandRegistry &registry, bool enforce) : registry_(registry), enforce_(enforce) {}
    void handle(RequestContext &ctx) const override;

private:
    const CommandRegistry &registry_;
    bool enforce_;
};

class DispatchHandler final : public Handler {
public:
    explicit DispatchHandler(const CommandRegistry &registry) : registry_(registry) {}
    void handle(RequestContext &ctx) const override;

private:
    const CommandRegistry &registry_;
};

namespace scope {
inline constexpr std::string_view Subscribe = "broker:subscribe";
inline constexpr std::string_view Publish = "broker:publish";
inline constexpr std::string_view Admin = "broker:admin";
} // namespace scope

} // namespace rs

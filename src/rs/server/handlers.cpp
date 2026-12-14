#include "rs/server/handlers.hpp"

#include "rs/core/log.hpp"
#include "rs/pubsub/broker.hpp"
#include "rs/pubsub/topic.hpp"
#include "rs/server/broker_server.hpp"

namespace rs {

// ---- chain ------------------------------------------------------------------

void RateLimitHandler::handle(RequestContext &ctx) const
{
    if (ctx.session.bucket.tryConsume()) {
        Handler::handle(ctx);
        return;
    }
    ctx.server.metrics().rateLimited.fetch_add(1, std::memory_order_relaxed);
    ctx.session.reply(msg::error("rate_limited", "too many requests"));
    if (++ctx.session.violations >= maxViolations_) ctx.conn->forceClose();
}

void AuthenticationHandler::handle(RequestContext &ctx) const
{
    Session &s = ctx.session;
    if (ctx.cmd.verb == "AUTH") {
        if (!verifier_) {
            s.reply(msg::ok("AUTH", "authentication disabled"));
            return;
        }
        const jwt::Result r = verifier_->verify(ctx.cmd.args);
        if (const auto *err = std::get_if<jwt::Error>(&r)) {
            ctx.server.metrics().authFailed.fetch_add(1, std::memory_order_relaxed);
            log::info(ctx.conn->name(), " from ", ctx.conn->peer().toString(), ": auth failed: ", jwt::toString(*err));
            s.reply(msg::error("unauthorized", jwt::toString(*err)));
            ctx.conn->shutdown();                  // one try per connection: no online guessing
            return;
        }
        s.claims = std::get<jwt::Claims>(r);
        s.authenticated = true;
        ctx.server.metrics().authOk.fetch_add(1, std::memory_order_relaxed);
        log::info(ctx.conn->name(), ": authenticated as '", s.claims.subject, "'");
        s.reply(msg::authenticated(s.claims.subject));
        return;
    }
    if (verifier_ && !s.authenticated && ctx.cmd.verb != "PING") {
        s.reply(msg::error("unauthorized", "send AUTH <jwt> first"));
        return;
    }
    Handler::handle(ctx);
}

void AuthorizationHandler::handle(RequestContext &ctx) const
{
    // Authentication says who you are; authorization says what you may do.
    if (enforce_) {
        if (const Command *cmd = registry_.find(ctx.cmd.verb)) {
            const std::string_view need = cmd->requiredScope();
            if (!need.empty() && !ctx.session.claims.hasScope(need)) {
                ctx.session.reply(msg::error("forbidden", "missing scope " + std::string(need)));
                return;
            }
        }
    }
    Handler::handle(ctx);
}

void DispatchHandler::handle(RequestContext &ctx) const
{
    if (const Command *cmd = registry_.find(ctx.cmd.verb)) cmd->execute(ctx);
    else ctx.session.reply(msg::error("unknown_command", std::string(ctx.cmd.verb)));
}

// ---- commands ---------------------------------------------------------------

namespace {

class PingCommand final : public Command {
public:
    void execute(RequestContext &ctx) const override { ctx.session.reply(msg::pong()); }
};

class SubscribeCommand final : public Command {
public:
    std::string_view requiredScope() const override { return scope::Subscribe; }
    void execute(RequestContext &ctx) const override
    {
        const std::string t(ctx.cmd.args);
        if (!topic::isValid(t)) return ctx.session.reply(msg::error("bad_topic", t));
        if (ctx.session.subscriptions.size() >= ctx.server.config().maxSubscriptions)
            return ctx.session.reply(msg::error("limit", "too many subscriptions"));
        ctx.server.broker().subscribe(ctx.conn, t);
        ctx.session.subscriptions.insert(t);
        ctx.session.reply(msg::ok("SUB", t));
    }
};

class UnsubscribeCommand final : public Command {
public:
    std::string_view requiredScope() const override { return scope::Subscribe; }
    void execute(RequestContext &ctx) const override
    {
        const std::string t(ctx.cmd.args);
        ctx.server.broker().unsubscribe(ctx.conn, t);
        ctx.session.subscriptions.erase(t);
        ctx.session.reply(msg::ok("UNSUB", t));
    }
};

class PublishCommand final : public Command {
public:
    std::string_view requiredScope() const override { return scope::Publish; }
    void execute(RequestContext &ctx) const override
    {
        const std::string_view a = ctx.cmd.args;
        const auto sp = a.find(' ');
        const std::string_view t = a.substr(0, sp);
        if (!topic::isValid(t) || topic::isPattern(t)) return ctx.session.reply(msg::error("bad_topic", std::string(t)));
        const std::string_view payload = sp == std::string_view::npos ? std::string_view{} : a.substr(sp + 1);
        const std::uint64_t seq = ctx.server.broker().publish(t, payload);
        ctx.session.reply(msg::ok("PUB", std::to_string(seq)));
    }
};

class StatsCommand final : public Command {
public:
    std::string_view requiredScope() const override { return scope::Admin; }
    void execute(RequestContext &ctx) const override { ctx.session.reply(ctx.server.metrics().toJson()); }
};

} // namespace

CommandRegistry CommandRegistry::withDefaults()
{
    CommandRegistry r;
    r.add("PING", std::make_unique<PingCommand>());
    r.add("SUB", std::make_unique<SubscribeCommand>());
    r.add("UNSUB", std::make_unique<UnsubscribeCommand>());
    r.add("PUB", std::make_unique<PublishCommand>());
    r.add("STATS", std::make_unique<StatsCommand>());
    return r;
}

const Command *CommandRegistry::find(std::string_view verb) const
{
    const auto it = cmds_.find(verb);
    return it == cmds_.end() ? nullptr : it->second.get();
}

} // namespace rs

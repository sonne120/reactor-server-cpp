#include "rs/pubsub/metrics.hpp"

#include <nlohmann/json.hpp>

namespace rs {

std::string Metrics::toJson() const
{
    auto v = [](const std::atomic<std::uint64_t> &a) { return a.load(std::memory_order_relaxed); };
    return nlohmann::json{{"type", "stats"},
                          {"accepted", v(accepted)},
                          {"active", v(active)},
                          {"auth_ok", v(authOk)},
                          {"auth_failed", v(authFailed)},
                          {"published", v(published)},
                          {"delivered", v(delivered)},
                          {"dropped", v(dropped)},
                          {"slow_disconnects", v(slowDisconnects)},
                          {"rate_limited", v(rateLimited)},
                          {"timeouts", v(timeouts)}}
        .dump();
}

} // namespace rs

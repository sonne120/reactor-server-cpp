#pragma once

#include <atomic>
#include <cstdint>
#include <string>

namespace rs {

struct Metrics {
    std::atomic<std::uint64_t> accepted{0};
    std::atomic<std::uint64_t> active{0};
    std::atomic<std::uint64_t> authOk{0};
    std::atomic<std::uint64_t> authFailed{0};
    std::atomic<std::uint64_t> published{0};
    std::atomic<std::uint64_t> delivered{0};
    std::atomic<std::uint64_t> dropped{0};
    std::atomic<std::uint64_t> slowDisconnects{0};
    std::atomic<std::uint64_t> rateLimited{0};
    std::atomic<std::uint64_t> timeouts{0};

    std::string toJson() const;
};

} // namespace rs

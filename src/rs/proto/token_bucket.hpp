#pragma once

#include <algorithm>
#include <chrono>

namespace rs {

// Classic token bucket: `rate` tokens/s, bursts up to `capacity`.
class TokenBucket {
public:
    using Clock = std::chrono::steady_clock;

    TokenBucket(double ratePerSec, double capacity, Clock::time_point now = Clock::now())
        : rate_(ratePerSec), capacity_(capacity), tokens_(capacity), last_(now) {}

    bool tryConsume(double n = 1.0, Clock::time_point now = Clock::now())
    {
        const double elapsed = std::chrono::duration<double>(now - last_).count();
        last_ = now;
        tokens_ = std::min(capacity_, tokens_ + elapsed * rate_);
        if (tokens_ < n) return false;
        tokens_ -= n;
        return true;
    }

private:
    double rate_, capacity_, tokens_;
    Clock::time_point last_;
};

} // namespace rs

#pragma once

#include <string_view>

namespace rs::topic {

// "ticks.AAPL", "ticks.*" (prefix match), "*" (everything).
inline bool isValid(std::string_view t)
{
    if (t.empty() || t.size() > 128) return false;
    for (std::size_t i = 0; i < t.size(); ++i) {
        const char c = t[i];
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
                        c == '_' || c == '-' || (c == '*' && i + 1 == t.size());
        if (!ok) return false;
    }
    return true;
}

inline bool isPattern(std::string_view t) { return !t.empty() && t.back() == '*'; }

inline bool matches(std::string_view pattern, std::string_view topic)
{
    if (!isPattern(pattern)) return pattern == topic;
    pattern.remove_suffix(1);
    return topic.starts_with(pattern);
}

} // namespace rs::topic

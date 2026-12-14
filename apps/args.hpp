#pragma once

#include <cstdlib>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

// Minimal "--key value" / "--flag" parser for the two demo programs.
class Args {
public:
    Args(int argc, char **argv) : args_(argv + 1, argv + argc) {}

    bool flag(std::string_view name) const
    {
        for (const auto &a : args_)
            if (a == name) return true;
        return false;
    }
    std::string get(std::string_view name, std::string def = {}) const
    {
        for (std::size_t i = 0; i + 1 < args_.size(); ++i)
            if (args_[i] == name) return args_[i + 1];
        return def;
    }
    std::vector<std::string> all(std::string_view name) const
    {
        std::vector<std::string> out;
        for (std::size_t i = 0; i + 1 < args_.size(); ++i)
            if (args_[i] == name) out.push_back(args_[i + 1]);
        return out;
    }
    long num(std::string_view name, long def) const
    {
        const std::string v = get(name);
        return v.empty() ? def : std::stol(v);
    }
    std::string positional(std::size_t i) const { return i < args_.size() && args_[i][0] != '-' ? args_[i] : ""; }

private:
    std::vector<std::string> args_;
};

inline std::string envOr(const char *name, std::string def = {})
{
    const char *v = std::getenv(name);
    return v ? v : def;
}

#include "rs/core/log.hpp"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <thread>

namespace rs::log {
namespace {
std::atomic<Level> g_level{Level::Info};
std::mutex g_mutex;
constexpr const char *kNames[] = {"TRACE", "DEBUG", "INFO ", "WARN ", "ERROR"};
} // namespace

void setLevel(Level l) noexcept { g_level.store(l, std::memory_order_relaxed); }
Level level() noexcept { return g_level.load(std::memory_order_relaxed); }

Level parseLevel(std::string_view n) noexcept
{
    if (n == "trace") return Level::Trace;
    if (n == "debug") return Level::Debug;
    if (n == "warn") return Level::Warn;
    if (n == "error") return Level::Error;
    if (n == "off") return Level::Off;
    return Level::Info;
}

void write(Level l, std::string_view msg)
{
    using namespace std::chrono;
    const auto now = system_clock::now();
    const std::time_t t = system_clock::to_time_t(now);
    const auto ms = duration_cast<milliseconds>(now.time_since_epoch()).count() % 1000;
    std::tm tm{};
    ::localtime_r(&t, &tm);
    char ts[16];
    std::strftime(ts, sizeof ts, "%H:%M:%S", &tm);
    const auto tid = std::hash<std::thread::id>{}(std::this_thread::get_id()) % 100000;

    const std::lock_guard lock(g_mutex);
    std::fprintf(stderr, "%s.%03d %s [%05zu] %.*s\n", ts, int(ms), kNames[int(l)], tid, int(msg.size()), msg.data());
}

} // namespace rs::log

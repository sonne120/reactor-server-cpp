#pragma once

#include <atomic>
#include <sstream>
#include <string_view>

namespace rs::log {

enum class Level { Trace, Debug, Info, Warn, Error, Off };

void setLevel(Level level) noexcept;
Level level() noexcept;
Level parseLevel(std::string_view name) noexcept;
void write(Level level, std::string_view msg);

template <typename... Args>
void print(Level lvl, Args &&...args)
{
    if (lvl < level()) return;
    std::ostringstream os;
    (os << ... << std::forward<Args>(args));
    write(lvl, os.str());
}

template <typename... A> void trace(A &&...a) { print(Level::Trace, std::forward<A>(a)...); }
template <typename... A> void debug(A &&...a) { print(Level::Debug, std::forward<A>(a)...); }
template <typename... A> void info(A &&...a)  { print(Level::Info,  std::forward<A>(a)...); }
template <typename... A> void warn(A &&...a)  { print(Level::Warn,  std::forward<A>(a)...); }
template <typename... A> void error(A &&...a) { print(Level::Error, std::forward<A>(a)...); }

} // namespace rs::log

#pragma once

#include <cstdint>
#include <string>
#include <string_view>

// Server -> client messages: one JSON object per frame.
namespace rs::msg {

std::string hello(std::string_view server, bool authRequired);
std::string ok(std::string_view cmd, std::string_view detail = {});
std::string error(std::string_view code, std::string_view message);
std::string authenticated(std::string_view subject);
std::string data(std::string_view topic, std::uint64_t seq, std::int64_t tsMicros, std::string_view payload);
std::string pong();
std::string bye(std::string_view reason);

// Client -> server: "VERB args", e.g. "SUB ticks.*", "PUB chat hello world".
struct Command {
    std::string_view verb;
    std::string_view args;
};
Command parseCommand(std::string_view frame);

} // namespace rs::msg

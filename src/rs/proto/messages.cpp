#include "rs/proto/messages.hpp"

#include <nlohmann/json.hpp>

namespace rs::msg {
using json = nlohmann::json;

std::string hello(std::string_view server, bool authRequired)
{
    return json{{"type", "hello"}, {"server", server}, {"version", 1}, {"auth", authRequired}}.dump();
}
std::string ok(std::string_view cmd, std::string_view detail)
{
    json j{{"type", "ok"}, {"cmd", cmd}};
    if (!detail.empty()) j["detail"] = detail;
    return j.dump();
}
std::string error(std::string_view code, std::string_view message)
{
    return json{{"type", "error"}, {"code", code}, {"message", message}}.dump();
}
std::string authenticated(std::string_view subject)
{
    return json{{"type", "authenticated"}, {"sub", subject}}.dump();
}
std::string data(std::string_view topic, std::uint64_t seq, std::int64_t ts, std::string_view payload)
{
    // invalid UTF-8 in user payloads is replaced instead of throwing
    return json{{"type", "msg"}, {"topic", topic}, {"seq", seq}, {"ts", ts}, {"data", payload}}
        .dump(-1, ' ', false, json::error_handler_t::replace);
}
std::string pong() { return R"({"type":"pong"})"; }
std::string bye(std::string_view reason) { return json{{"type", "bye"}, {"reason", reason}}.dump(); }

Command parseCommand(std::string_view f)
{
    while (!f.empty() && (f.back() == '\n' || f.back() == '\r' || f.back() == ' ')) f.remove_suffix(1);
    const auto sp = f.find(' ');
    if (sp == std::string_view::npos) return {f, {}};
    std::string_view args = f.substr(sp + 1);
    while (!args.empty() && args.front() == ' ') args.remove_prefix(1);
    return {f.substr(0, sp), args};
}

} // namespace rs::msg

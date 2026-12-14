#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace rs::base64url {

std::string encode(std::string_view bytes);                    // RFC 4648 §5, no padding
std::optional<std::string> decode(std::string_view text);      // rejects non-alphabet input

} // namespace rs::base64url

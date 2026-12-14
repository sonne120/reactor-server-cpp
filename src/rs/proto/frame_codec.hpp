#pragma once

#include "rs/core/buffer.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace rs::frame {

// Wire format:   +----------------+------------------------+
//                | u32 length, BE |  payload (length bytes) |
//                +----------------+------------------------+
// TCP is a byte stream; the prefix restores message boundaries.

inline constexpr std::size_t kHeader = 4;

inline std::string encode(std::string_view payload)
{
    const auto n = std::uint32_t(payload.size());
    std::string out;
    out.reserve(kHeader + payload.size());
    out += char(n >> 24);
    out += char(n >> 16);
    out += char(n >> 8);
    out += char(n);
    out.append(payload);
    return out;
}

enum class Status { Frame, NeedMore, TooLarge };

struct Decoded {
    Status status;
    std::string payload;
};

// Extracts one frame from the front of `in`. A length above `maxPayload` is a
// protocol violation (and a memory DoS attempt): the caller must drop the peer.
inline Decoded decode(Buffer &in, std::size_t maxPayload)
{
    if (in.readable() < kHeader) return {Status::NeedMore, {}};
    const std::uint32_t n = in.peekU32BE();
    if (n > maxPayload) return {Status::TooLarge, {}};
    if (in.readable() < kHeader + n) return {Status::NeedMore, {}};
    in.retrieve(kHeader);
    return {Status::Frame, in.retrieveAsString(n)};
}

} // namespace rs::frame

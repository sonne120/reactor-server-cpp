#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace rs::crypto {

using Digest256 = std::array<std::uint8_t, 32>;

// FIPS 180-4 SHA-256, streaming. No dependencies; checked against NIST vectors.
class Sha256 {
public:
    Sha256() noexcept { reset(); }
    void reset() noexcept;
    void update(const void *data, std::size_t len) noexcept;
    void update(std::string_view s) noexcept { update(s.data(), s.size()); }
    Digest256 finish() noexcept;

    static Digest256 hash(std::string_view s) noexcept;

private:
    void compress(const std::uint8_t *block) noexcept;

    std::array<std::uint32_t, 8> h_{};
    std::array<std::uint8_t, 64> block_{};
    std::size_t used_ = 0;
    std::uint64_t totalBits_ = 0;
};

// RFC 2104 HMAC over SHA-256.
Digest256 hmacSha256(std::string_view key, std::string_view message) noexcept;

// Compares in time independent of where the first mismatch is (no timing oracle).
bool constantTimeEqual(std::string_view a, std::string_view b) noexcept;

std::string_view asView(const Digest256 &d) noexcept;

} // namespace rs::crypto

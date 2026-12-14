#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <variant>

namespace rs::jwt {

struct Claims {
    std::string subject;
    std::string issuer;
    std::string audience;
    std::set<std::string> scopes;             // "scope": "a b c"
    std::int64_t issuedAt = 0;
    std::int64_t notBefore = 0;
    std::int64_t expiresAt = 0;

    bool hasScope(std::string_view s) const { return scopes.contains(std::string(s)); }
};

enum class Error {
    Malformed,          // not three dot-separated parts
    BadEncoding,        // invalid base64url
    BadJson,
    UnsupportedAlg,     // anything but HS256 -- blocks "alg":"none" and alg confusion
    BadSignature,
    Expired,
    NotYetValid,
    MissingExpiry,
    WrongIssuer,
    WrongAudience,
};
const char *toString(Error e) noexcept;

using Result = std::variant<Claims, Error>;
using NowFn = std::function<std::int64_t()>;   // unix seconds; injectable for tests

std::int64_t systemNow();

// Builder: a readable way to mint tokens.
//   auto t = jwt::TokenBuilder().subject("vitah").issuer("rs").audience("rs-broker")
//                .scope("broker:subscribe").ttl(1h).sign(secret);
class TokenBuilder {
public:
    explicit TokenBuilder(NowFn now = systemNow) : now_(std::move(now)) {}
    TokenBuilder &subject(std::string v) { c_.subject = std::move(v); return *this; }
    TokenBuilder &issuer(std::string v) { c_.issuer = std::move(v); return *this; }
    TokenBuilder &audience(std::string v) { c_.audience = std::move(v); return *this; }
    TokenBuilder &scope(std::string v) { c_.scopes.insert(std::move(v)); return *this; }
    TokenBuilder &ttl(std::chrono::seconds v) { ttl_ = v; return *this; }
    TokenBuilder &notBefore(std::int64_t v) { c_.notBefore = v; return *this; }
    std::string sign(std::string_view key) const;

private:
    NowFn now_;
    Claims c_;
    std::chrono::seconds ttl_{3600};
};

// HS256 verifier. Checks, in this order: shape, alg, signature (constant time),
// then exp / nbf (with leeway), iss, aud. Claims are only parsed after the signature
// is valid, so unauthenticated input never reaches the JSON parser's full surface.
class Verifier {
public:
    struct Options {
        std::string key;
        std::string issuer;                       // empty: not checked
        std::string audience;                     // empty: not checked
        std::chrono::seconds leeway{30};
        NowFn now = systemNow;
    };
    explicit Verifier(Options o) : o_(std::move(o)) {}
    Result verify(std::string_view token) const;

private:
    Options o_;
};

} // namespace rs::jwt

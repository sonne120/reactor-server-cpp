#include "rs/auth/jwt.hpp"

#include "rs/auth/base64url.hpp"
#include "rs/auth/sha256.hpp"

#include <nlohmann/json.hpp>

namespace rs::jwt {
namespace {
using json = nlohmann::json;

std::string signingInput(std::string_view headerB64, std::string_view payloadB64)
{
    std::string s;
    s.reserve(headerB64.size() + 1 + payloadB64.size());
    s.append(headerB64).append(".").append(payloadB64);
    return s;
}

std::string mac(std::string_view key, std::string_view input)
{
    return base64url::encode(crypto::asView(crypto::hmacSha256(key, input)));
}

std::string joinScopes(const std::set<std::string> &scopes)
{
    std::string out;
    for (const auto &s : scopes) out += (out.empty() ? "" : " ") + s;
    return out;
}
} // namespace

const char *toString(Error e) noexcept
{
    switch (e) {
    case Error::Malformed: return "malformed token";
    case Error::BadEncoding: return "bad base64url";
    case Error::BadJson: return "bad json";
    case Error::UnsupportedAlg: return "unsupported alg";
    case Error::BadSignature: return "bad signature";
    case Error::Expired: return "token expired";
    case Error::NotYetValid: return "token not yet valid";
    case Error::MissingExpiry: return "missing exp";
    case Error::WrongIssuer: return "wrong issuer";
    case Error::WrongAudience: return "wrong audience";
    }
    return "?";
}

std::int64_t systemNow()
{
    using namespace std::chrono;
    return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
}

std::string TokenBuilder::sign(std::string_view key) const
{
    const std::int64_t now = now_();
    json p;
    if (!c_.subject.empty()) p["sub"] = c_.subject;
    if (!c_.issuer.empty()) p["iss"] = c_.issuer;
    if (!c_.audience.empty()) p["aud"] = c_.audience;
    if (!c_.scopes.empty()) p["scope"] = joinScopes(c_.scopes);
    if (c_.notBefore) p["nbf"] = c_.notBefore;
    p["iat"] = now;
    p["exp"] = now + ttl_.count();

    const std::string h = base64url::encode(R"({"alg":"HS256","typ":"JWT"})");
    const std::string b = base64url::encode(p.dump());
    const std::string input = signingInput(h, b);
    return input + "." + mac(key, input);
}

Result Verifier::verify(std::string_view token) const
{
    const auto d1 = token.find('.');
    const auto d2 = d1 == std::string_view::npos ? d1 : token.find('.', d1 + 1);
    if (d1 == std::string_view::npos || d2 == std::string_view::npos || token.find('.', d2 + 1) != std::string_view::npos)
        return Error::Malformed;
    const std::string_view h64 = token.substr(0, d1);
    const std::string_view p64 = token.substr(d1 + 1, d2 - d1 - 1);
    const std::string_view s64 = token.substr(d2 + 1);

    const auto header = base64url::decode(h64);
    if (!header) return Error::BadEncoding;
    const json hj = json::parse(*header, nullptr, /*allow_exceptions=*/false);
    if (!hj.is_object()) return Error::BadJson;
    if (hj.value("alg", "") != "HS256") return Error::UnsupportedAlg;

    if (!crypto::constantTimeEqual(mac(o_.key, signingInput(h64, p64)), s64)) return Error::BadSignature;

    const auto payload = base64url::decode(p64);
    if (!payload) return Error::BadEncoding;
    const json pj = json::parse(*payload, nullptr, false);
    if (!pj.is_object()) return Error::BadJson;

    Claims c;
    c.subject = pj.value("sub", "");
    c.issuer = pj.value("iss", "");
    c.audience = pj.value("aud", "");
    c.issuedAt = pj.value("iat", std::int64_t{0});
    c.notBefore = pj.value("nbf", std::int64_t{0});
    if (!pj.contains("exp") || !pj["exp"].is_number_integer()) return Error::MissingExpiry;
    c.expiresAt = pj["exp"].get<std::int64_t>();
    const std::string scope = pj.value("scope", "");
    for (std::size_t pos = 0; pos < scope.size();) {
        const std::size_t sp = scope.find(' ', pos);
        const std::size_t end = sp == std::string::npos ? scope.size() : sp;
        if (end > pos) c.scopes.insert(scope.substr(pos, end - pos));
        pos = end + 1;
    }

    const std::int64_t now = o_.now();
    const std::int64_t leeway = o_.leeway.count();
    if (now - leeway >= c.expiresAt) return Error::Expired;
    if (c.notBefore && now + leeway < c.notBefore) return Error::NotYetValid;
    if (!o_.issuer.empty() && c.issuer != o_.issuer) return Error::WrongIssuer;
    if (!o_.audience.empty() && c.audience != o_.audience) return Error::WrongAudience;
    return c;
}

} // namespace rs::jwt

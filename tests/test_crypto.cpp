#include "rs/auth/base64url.hpp"
#include "rs/auth/jwt.hpp"
#include "rs/auth/sha256.hpp"

#include <gtest/gtest.h>

using namespace rs;

namespace {
std::string hex(const crypto::Digest256 &d)
{
    static const char *k = "0123456789abcdef";
    std::string s;
    for (auto b : d) { s += k[b >> 4]; s += k[b & 15]; }
    return s;
}
std::string unhex(std::string_view h)
{
    std::string out;
    for (std::size_t i = 0; i < h.size(); i += 2) out += char(std::stoi(std::string(h.substr(i, 2)), nullptr, 16));
    return out;
}
} // namespace

// FIPS 180-4 / NIST CAVP examples.
TEST(Sha256, NistVectors)
{
    EXPECT_EQ(hex(crypto::Sha256::hash("")), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    EXPECT_EQ(hex(crypto::Sha256::hash("abc")), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    EXPECT_EQ(hex(crypto::Sha256::hash("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")),
              "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

TEST(Sha256, StreamingEqualsOneShotAcrossBlockBoundaries)
{
    crypto::Sha256 h;
    const std::string chunk(1000, 'a');
    for (int i = 0; i < 1000; ++i) h.update(chunk);
    EXPECT_EQ(hex(h.finish()), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");   // 10^6 x 'a'
}

// RFC 4231 test cases 1, 2 and 6 (key longer than the block size).
TEST(HmacSha256, Rfc4231)
{
    EXPECT_EQ(hex(crypto::hmacSha256(std::string(20, '\x0b'), "Hi There")),
              "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
    EXPECT_EQ(hex(crypto::hmacSha256("Jefe", "what do ya want for nothing?")),
              "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    EXPECT_EQ(hex(crypto::hmacSha256(std::string(131, '\xaa'), "Test Using Larger Than Block-Size Key - Hash Key First")),
              "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
    EXPECT_EQ(unhex("ab").size(), 1u);
}

TEST(ConstantTimeEqual, Basics)
{
    EXPECT_TRUE(crypto::constantTimeEqual("abc", "abc"));
    EXPECT_FALSE(crypto::constantTimeEqual("abc", "abd"));
    EXPECT_FALSE(crypto::constantTimeEqual("abc", "ab"));
}

TEST(Base64Url, RoundTripAllLengths)
{
    std::string bytes;
    for (int i = 0; i < 300; ++i) {
        const std::string enc = base64url::encode(bytes);
        EXPECT_EQ(enc.find_first_of("+/="), std::string::npos);
        ASSERT_EQ(base64url::decode(enc), bytes) << i;
        bytes += char(i * 37);
    }
}

TEST(Base64Url, RejectsInvalid)
{
    EXPECT_FALSE(base64url::decode("ab+c"));
    EXPECT_FALSE(base64url::decode("a"));
    EXPECT_FALSE(base64url::decode("ab=="));
}

class JwtTest : public ::testing::Test {
protected:
    static constexpr std::int64_t kNow = 1'800'000'000;
    const std::string key = "0123456789abcdef-test-key";
    jwt::NowFn now = [] { return kNow; };

    jwt::TokenBuilder builder() const
    {
        return jwt::TokenBuilder(now).subject("alice").issuer("rs").audience("broker").scope("broker:subscribe");
    }
    jwt::Verifier verifier(std::int64_t at = kNow) const
    {
        return jwt::Verifier({key, "rs", "broker", std::chrono::seconds(30), [at] { return at; }});
    }
    static jwt::Error errorOf(const jwt::Result &r) { return std::get<jwt::Error>(r); }
};

TEST_F(JwtTest, ValidTokenYieldsClaims)
{
    const auto r = verifier().verify(builder().scope("broker:publish").sign(key));
    ASSERT_TRUE(std::holds_alternative<jwt::Claims>(r));
    const auto &c = std::get<jwt::Claims>(r);
    EXPECT_EQ(c.subject, "alice");
    EXPECT_TRUE(c.hasScope("broker:subscribe"));
    EXPECT_TRUE(c.hasScope("broker:publish"));
    EXPECT_FALSE(c.hasScope("broker:admin"));
}

TEST_F(JwtTest, ExpiryRespectsLeeway)
{
    const std::string t = builder().ttl(std::chrono::seconds(60)).sign(key);
    EXPECT_TRUE(std::holds_alternative<jwt::Claims>(verifier(kNow + 80).verify(t)));     // 20 s late, within leeway
    EXPECT_EQ(errorOf(verifier(kNow + 91).verify(t)), jwt::Error::Expired);
}

TEST_F(JwtTest, NotBefore)
{
    const std::string t = builder().notBefore(kNow + 600).sign(key);
    EXPECT_EQ(errorOf(verifier().verify(t)), jwt::Error::NotYetValid);
}

TEST_F(JwtTest, WrongKeyIssuerAudience)
{
    EXPECT_EQ(errorOf(verifier().verify(builder().sign("another-key-of-16b"))), jwt::Error::BadSignature);
    EXPECT_EQ(errorOf(verifier().verify(builder().issuer("evil").sign(key))), jwt::Error::WrongIssuer);
    EXPECT_EQ(errorOf(verifier().verify(builder().audience("other").sign(key))), jwt::Error::WrongAudience);
}

TEST_F(JwtTest, TamperedPayloadFailsSignature)
{
    std::string t = builder().sign(key);
    const auto d1 = t.find('.'), d2 = t.rfind('.');
    std::string payload = *base64url::decode(t.substr(d1 + 1, d2 - d1 - 1));
    payload.replace(payload.find("alice"), 5, "admin");
    t = t.substr(0, d1 + 1) + base64url::encode(payload) + t.substr(d2);
    EXPECT_EQ(errorOf(verifier().verify(t)), jwt::Error::BadSignature);
}

TEST_F(JwtTest, AlgNoneAndMalformedAreRejected)
{
    const std::string none = base64url::encode(R"({"alg":"none"})") + "." + base64url::encode(R"({"exp":9999999999})") + ".";
    EXPECT_EQ(errorOf(verifier().verify(none)), jwt::Error::UnsupportedAlg);
    EXPECT_EQ(errorOf(verifier().verify("abc")), jwt::Error::Malformed);
    EXPECT_EQ(errorOf(verifier().verify("a.b.c.d")), jwt::Error::Malformed);
    EXPECT_EQ(errorOf(verifier().verify("@@.b.c")), jwt::Error::BadEncoding);
}

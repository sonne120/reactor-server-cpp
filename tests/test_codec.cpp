#include "rs/core/buffer.hpp"
#include "rs/proto/frame_codec.hpp"
#include "rs/proto/messages.hpp"
#include "rs/proto/token_bucket.hpp"
#include "rs/pubsub/backpressure.hpp"
#include "rs/pubsub/topic.hpp"

#include <gtest/gtest.h>
#include <unistd.h>

using namespace rs;

TEST(FrameCodec, SplitAtEveryByte)
{
    const std::vector<std::string> msgs{"hello", "", std::string(70'000, 'x'), "\xd0\xbf\xd1\x80\xd0\xb8"};
    std::string wire;
    for (const auto &m : msgs) wire += frame::encode(m);

    for (const std::size_t chunk : {std::size_t(1), std::size_t(3), std::size_t(4096), wire.size()}) {
        Buffer in;
        std::vector<std::string> got;
        for (std::size_t off = 0; off < wire.size(); off += chunk) {
            in.append(std::string_view(wire).substr(off, chunk));
            for (;;) {
                auto d = frame::decode(in, 1u << 20);
                if (d.status != frame::Status::Frame) break;
                got.push_back(std::move(d.payload));
            }
        }
        EXPECT_EQ(got, msgs) << "chunk " << chunk;
        EXPECT_EQ(in.readable(), 0u);
    }
}

TEST(FrameCodec, OversizedLengthIsDetectedBeforeTheBody)
{
    Buffer in;
    in.append(frame::encode(std::string(100, 'x')).substr(0, 4));   // header only
    EXPECT_EQ(frame::decode(in, 64).status, frame::Status::TooLarge);
}

TEST(Buffer, ReadFdSpillsIntoStackBuffer)
{
    int p[2];
    ASSERT_EQ(::pipe(p), 0);
    const std::string data(50'000, 'z');
    ASSERT_EQ(::write(p[1], data.data(), data.size()), ssize_t(data.size()));
    Buffer b(16);                                    // tiny: most bytes go through the spill area
    EXPECT_EQ(b.readFd(p[0]), long(data.size()));
    EXPECT_EQ(b.view(), data);
    b.retrieve(49'990);
    b.append("abc");
    EXPECT_EQ(b.view(), "zzzzzzzzzzabc");
    ::close(p[0]);
    ::close(p[1]);
}

TEST(Topic, Matching)
{
    EXPECT_TRUE(topic::matches("ticks.AAPL", "ticks.AAPL"));
    EXPECT_FALSE(topic::matches("ticks.AAPL", "ticks.MSFT"));
    EXPECT_TRUE(topic::matches("ticks.*", "ticks.MSFT"));
    EXPECT_FALSE(topic::matches("ticks.*", "news.MSFT"));
    EXPECT_TRUE(topic::matches("*", "anything"));
    EXPECT_TRUE(topic::isValid("a.b-c_d.*"));
    EXPECT_FALSE(topic::isValid("a*b"));
    EXPECT_FALSE(topic::isValid("with space"));
    EXPECT_FALSE(topic::isValid(""));
}

TEST(Messages, ParseCommand)
{
    auto c = msg::parseCommand("PUB chat hello  world\r\n");
    EXPECT_EQ(c.verb, "PUB");
    EXPECT_EQ(c.args, "chat hello  world");
    c = msg::parseCommand("PING");
    EXPECT_EQ(c.verb, "PING");
    EXPECT_TRUE(c.args.empty());
}

TEST(TokenBucket, BurstThenRate)
{
    const auto t0 = TokenBucket::Clock::now();
    TokenBucket b(10, 3, t0);
    EXPECT_TRUE(b.tryConsume(1, t0));
    EXPECT_TRUE(b.tryConsume(1, t0));
    EXPECT_TRUE(b.tryConsume(1, t0));
    EXPECT_FALSE(b.tryConsume(1, t0));
    EXPECT_TRUE(b.tryConsume(1, t0 + std::chrono::milliseconds(100)));   // 10/s refills one in 100 ms
    EXPECT_FALSE(b.tryConsume(1, t0 + std::chrono::milliseconds(150)));
}

TEST(Backpressure, DropThenDisconnect)
{
    const DropThenDisconnect p(1000, 3);
    using D = BackpressurePolicy::Decision;
    EXPECT_EQ(p.decide(0, 100, 0), D::Send);
    EXPECT_EQ(p.decide(950, 100, 0), D::Drop);
    EXPECT_EQ(p.decide(950, 100, 1), D::Drop);
    EXPECT_EQ(p.decide(950, 100, 2), D::Disconnect);       // third miss in a row
    EXPECT_EQ(p.decide(100, 100, 2), D::Send);             // caught up: counter is reset by the broker
}

#include "rs/io/channel.hpp"
#include "rs/io/event_loop.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <thread>
#include <unistd.h>

using namespace rs;
using namespace std::chrono_literals;

// Every test runs against every Poller strategy this platform has.
class EventLoopTest : public ::testing::TestWithParam<PollerKind> {
protected:
    struct Pipe {
        int r = -1, w = -1;
        Pipe() { int p[2]; if (::pipe(p) == 0) { r = p[0]; w = p[1]; } }
        ~Pipe() { ::close(r); ::close(w); }
    };
};

TEST_P(EventLoopTest, ReadableDispatchAndRemoveInsideCallback)
{
    EventLoop loop(GetParam());
    Pipe p;
    Channel ch(&loop, p.r);
    int calls = 0;
    ch.onRead([&] {
        char buf[8];
        EXPECT_EQ(::read(p.r, buf, sizeof buf), 3);
        ++calls;
        ch.disableAll();
        ch.remove();
        loop.quit();
    });
    ch.enableReading();
    ASSERT_EQ(::write(p.w, "abc", 3), 3);
    loop.loop();
    EXPECT_EQ(calls, 1);
}

TEST_P(EventLoopTest, WritableInterestOnlyWhenAsked)
{
    EventLoop loop(GetParam());
    Pipe p;
    Channel ch(&loop, p.w);
    int writable = 0;
    ch.onWrite([&] {
        ++writable;
        ch.disableWriting();
    });
    ch.enableWriting();
    loop.runAfter(50ms, [&] { loop.quit(); });
    loop.loop();
    EXPECT_EQ(writable, 1);          // one event, then interest dropped: no busy loop
    ch.remove();
}

TEST_P(EventLoopTest, CrossThreadTasksAndQuit)
{
    EventLoop *loopPtr = nullptr;
    std::atomic<int> ran{0};
    std::atomic<bool> ready{false}, release{false};
    std::thread t([&] {
        EventLoop loop(GetParam());
        loopPtr = &loop;
        ready = true;
        loop.loop();                 // blocks in epoll_wait / kevent / poll
        while (!release) std::this_thread::yield();
    });
    while (!ready) std::this_thread::yield();
    for (int i = 0; i < 1000; ++i) loopPtr->queueInLoop([&] { ++ran; });
    while (ran < 1000) std::this_thread::sleep_for(1ms);
    loopPtr->quit();                 // must wake the blocked poll
    release = true;
    t.join();
    EXPECT_EQ(ran, 1000);
}

TEST_P(EventLoopTest, TimersRunOnTheLoop)
{
    EventLoop loop(GetParam());
    int ticks = 0;
    const auto start = Clock::now();
    const TimerId every = loop.runEvery(10ms, [&] { ++ticks; });
    loop.runAfter(55ms, [&] {
        loop.cancel(every);
        loop.quit();
    });
    loop.loop();
    EXPECT_GE(ticks, 4);
    EXPECT_LE(ticks, 6);
    EXPECT_GE(Clock::now() - start, 55ms);
}

TEST(EventLoop, OnePerThread)
{
    EventLoop a;
    EXPECT_THROW(EventLoop b, std::logic_error);
    EXPECT_EQ(EventLoop::current(), &a);
}

INSTANTIATE_TEST_SUITE_P(Pollers, EventLoopTest, ::testing::ValuesIn(Poller::available()),
                         [](const auto &p) { return std::string(Poller::name(p.param)); });

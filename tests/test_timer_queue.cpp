#include "rs/io/timer_queue.hpp"

#include <gtest/gtest.h>

using namespace rs;
using namespace std::chrono_literals;

TEST(TimerQueue, FiresInDeadlineOrder)
{
    TimerQueue q;
    const auto t0 = Clock::now();
    std::vector<int> order;
    q.add(t0 + 30ms, {}, [&] { order.push_back(3); });
    q.add(t0 + 10ms, {}, [&] { order.push_back(1); });
    q.add(t0 + 20ms, {}, [&] { order.push_back(2); });
    EXPECT_EQ(q.msUntilNext(t0), 10);
    EXPECT_EQ(q.runExpired(t0 + 25ms), 2u);
    EXPECT_EQ(q.runExpired(t0 + 40ms), 1u);
    EXPECT_EQ(order, (std::vector<int>{1, 2, 3}));
    EXPECT_FALSE(q.msUntilNext(t0));
}

TEST(TimerQueue, CancelAndRepeat)
{
    TimerQueue q;
    const auto t0 = Clock::now();
    int a = 0, b = 0;
    const TimerId ia = q.add(t0 + 10ms, {}, [&] { ++a; });
    const TimerId ib = q.add(t0 + 10ms, 10ms, [&] { ++b; });
    q.cancel(ia);
    q.runExpired(t0 + 10ms);
    q.runExpired(t0 + 20ms);
    q.runExpired(t0 + 30ms);
    EXPECT_EQ(a, 0);
    EXPECT_EQ(b, 3);
    q.cancel(ib);
    q.runExpired(t0 + 100ms);
    EXPECT_EQ(b, 3);
    EXPECT_EQ(q.size(), 0u);
}

TEST(TimerQueue, TaskMayCancelAnotherDueTimer)
{
    TimerQueue q;
    const auto t0 = Clock::now();
    int second = 0;
    TimerId victim;
    q.add(t0, {}, [&] { q.cancel(victim); });
    victim = q.add(t0 + 1ms, {}, [&] { ++second; });
    q.runExpired(t0 + 5ms);
    EXPECT_EQ(second, 0);
}

#include "tacoma/sim/Clock.h"

#include <gtest/gtest.h>

TEST(SteadyClockTest, ReturnsMonotonicTimePoints) {
    const tacoma::sim::SteadyClock clock;

    const auto first = clock.now();
    const auto second = clock.now();

    EXPECT_GE(second, first);
}

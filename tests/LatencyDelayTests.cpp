#include "dsp/LatencyDelay.h"

#include <gtest/gtest.h>

#include <vector>

using tmq::dsp::LatencyDelay;

TEST (LatencyDelay, ZeroDelayPassesThrough)
{
    LatencyDelay d;
    d.prepare (16);
    std::vector<float> x { 1, 2, 3, 4 };
    d.process (0, x.data(), 4);
    EXPECT_EQ (x, (std::vector<float> { 1, 2, 3, 4 }));
}

TEST (LatencyDelay, DelaysEachChannelByWholeSamplesAcrossBlocks)
{
    LatencyDelay d;
    d.prepare (16);
    d.setDelay (5);
    std::vector<float> a (12), b (12);
    for (int i = 0; i < 12; ++i)
    {
        a[(size_t) i] = (float) (i + 1);
        b[(size_t) i] = (float) (-(i + 1));
    }
    // Uneven blocks, both channels independent.
    d.process (0, a.data(), 3);
    d.process (0, a.data() + 3, 9);
    d.process (1, b.data(), 12);
    for (int i = 0; i < 12; ++i)
    {
        EXPECT_EQ (a[(size_t) i], i < 5 ? 0.0f : (float) (i - 4)) << i;
        EXPECT_EQ (b[(size_t) i], i < 5 ? 0.0f : (float) (-(i - 4))) << i;
    }
}

TEST (LatencyDelay, DelayIsClampedToWhatWasPrepared)
{
    LatencyDelay d;
    d.prepare (4);
    d.setDelay (100);
    EXPECT_EQ (d.getDelay(), 4);
}

#include "dsp/BypassSwitch.h"

#include <gtest/gtest.h>

#include <cmath>

using tmq::dsp::BypassSwitch;

namespace
{
    constexpr double fs = 48000.0;
    int ms (double m) { return static_cast<int> (std::lround (m * 0.001 * fs)); }
}

TEST (BypassSwitch, StartsWhereItWasPrepared)
{
    BypassSwitch s;
    s.prepare (fs, false);
    float wet, dry;
    s.next (wet, dry);
    EXPECT_EQ (wet, 1.0f);
    EXPECT_EQ (dry, 0.0f);
    EXPECT_FALSE (s.isFullyBypassed());

    s.prepare (fs, true);
    s.next (wet, dry);
    EXPECT_EQ (wet, 0.0f);
    EXPECT_EQ (dry, 1.0f);
    EXPECT_TRUE (s.isFullyBypassed());
}

TEST (BypassSwitch, NeverPlaysBothAtOnce)
{
    BypassSwitch s;
    s.prepare (fs, false);
    s.setLatency (100);
    float wet, dry;
    for (int i = 0; i < ms (200); ++i)
    {
        if (i == ms (20))  s.setBypassed (true);
        if (i == ms (60))  { s.setBypassed (false); s.processingRestarted(); }
        if (i == ms (62))  s.setBypassed (true);    // turn round mid-way
        if (i == ms (100)) { s.setBypassed (false); s.processingRestarted(); }
        s.next (wet, dry);
        ASSERT_TRUE (wet == 0.0f || dry == 0.0f) << i;
        ASSERT_GE (wet, 0.0f);
        ASSERT_LE (wet, 1.0f);
        ASSERT_GE (dry, 0.0f);
        ASSERT_LE (dry, 1.0f);
    }
    EXPECT_EQ (wet, 1.0f);
}

TEST (BypassSwitch, WaitsForLatencyPlusSettleBeforeFadingIn)
{
    BypassSwitch s;
    s.prepare (fs, true);
    s.setLatency (64);
    s.setBypassed (false);
    s.processingRestarted();
    float wet, dry;
    int firstWet = -1;
    for (int i = 0; i < ms (100) && firstWet < 0; ++i)
    {
        s.next (wet, dry);
        if (wet > 0.0f)
            firstWet = i;
    }
    EXPECT_GE (firstWet, 64 + ms (BypassSwitch::settleMs) - 1);
    EXPECT_LE (firstWet, 64 + ms (BypassSwitch::settleMs) + 1);
}

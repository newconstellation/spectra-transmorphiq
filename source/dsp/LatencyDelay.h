#pragma once

#include <algorithm>
#include <array>
#include <vector>

namespace tmq::dsp
{

/** Integer-sample delay for up to two channels, used to keep the dry path
    (global Mix, bypass) and any parallel path lined up with the oversampled
    wet path.
    Memory is allocated in prepare() only. */
class LatencyDelay
{
public:
    void prepare (int maxDelaySamples)
    {
        size = std::max (1, maxDelaySamples + 1);
        for (auto& b : buffers)
            b.assign (static_cast<size_t> (size), 0.0f);
        writePos = { 0, 0 };
        delay = 0;
    }

    void setDelay (int samples) noexcept
    {
        const auto d = std::clamp (samples, 0, size - 1);
        if (d != delay)
        {
            delay = d;
            for (auto& b : buffers)
                std::fill (b.begin(), b.end(), 0.0f);
        }
    }

    int getDelay() const noexcept { return delay; }

    /** Clears the stored samples (keeps the delay). */
    void reset() noexcept
    {
        for (auto& b : buffers)
            std::fill (b.begin(), b.end(), 0.0f);
    }

    void process (int channel, float* data, int numSamples) noexcept
    {
        if (delay == 0 || channel < 0 || channel > 1)
            return;

        auto& buf = buffers[static_cast<size_t> (channel)];
        auto& pos = writePos[static_cast<size_t> (channel)];
        for (int n = 0; n < numSamples; ++n)
        {
            buf[static_cast<size_t> (pos)] = data[n];
            auto readPos = pos - delay;
            if (readPos < 0)
                readPos += size;
            data[n] = buf[static_cast<size_t> (readPos)];
            if (++pos == size)
                pos = 0;
        }
    }

private:
    std::array<std::vector<float>, 2> buffers;
    std::array<int, 2> writePos { 0, 0 };
    int size = 1, delay = 0;
};

} // namespace tmq::dsp

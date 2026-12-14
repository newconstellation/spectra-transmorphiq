#pragma once

#include <cmath>
#include <functional>
#include <numbers>
#include <vector>

namespace tmq::test
{

/** Steady-state gain in dB of a block processor at one frequency. */
inline double measureGainDb (const std::function<void (float*, int)>& process,
                             double freqHz, double sampleRate = 48000.0)
{
    const int total = static_cast<int> (sampleRate);      // 1 s
    const int settle = total / 2;
    std::vector<float> buffer (static_cast<size_t> (total));

    for (int n = 0; n < total; ++n)
        buffer[static_cast<size_t> (n)] = static_cast<float> (0.25 * std::sin (2.0 * std::numbers::pi * freqHz * n / sampleRate));

    std::vector<float> input = buffer;

    constexpr int blockSize = 256;
    for (int start = 0; start < total; start += blockSize)
        process (buffer.data() + start, std::min (blockSize, total - start));

    double in = 0.0, out = 0.0;
    for (int n = settle; n < total; ++n)
    {
        in  += input[static_cast<size_t> (n)] * input[static_cast<size_t> (n)];
        out += buffer[static_cast<size_t> (n)] * buffer[static_cast<size_t> (n)];
    }
    return 10.0 * std::log10 (out / in);
}

} // namespace tmq::test

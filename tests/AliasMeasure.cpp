// Measures the saturators' aliasing, CPU and harmonic top end for every
// character, anti-alias mode and oversampling factor.
//
//   tm_alias
//
// Each run drives a sine straight into one AnalogSaturator at the
// oversampled rate (an ideal upsampler), then reads its spectrum up to
// 20 kHz: everything there that is not a harmonic of the tone (or DC) is
// aliasing, folded at the rate the saturator runs at. The decimation filter
// is taken as ideal (JUCE's half-band filters stop at about -90 dB or
// better). Not part of ctest: a report, not a pass/fail check.

#include "dsp/AnalogSaturator.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <numbers>
#include <vector>

using tmq::dsp::AnalogSaturator;
using Character = AnalogSaturator::Character;
using AntiAlias = AnalogSaturator::AntiAlias;

namespace
{
    constexpr double fs = 48000.0;
    constexpr int baseSize = 32768;   // FFT length at 1x (scaled with the factor): 1.46 Hz bins
    constexpr double audibleTop = 20000.0;
    constexpr const char* characterNames[] { "Tape", "Tube", "Iron", "Clip" };
    constexpr const char* modeNames[] { "Off", "ADAA", "ADAA 2" };

    void fft (std::vector<std::complex<double>>& a)
    {
        const auto n = a.size();
        for (size_t i = 1, j = 0; i < n; ++i)
        {
            auto bit = n >> 1;
            for (; j & bit; bit >>= 1)
                j ^= bit;
            j ^= bit;
            if (i < j)
                std::swap (a[i], a[j]);
        }
        for (size_t len = 2; len <= n; len <<= 1)
        {
            const auto w = std::polar (1.0, -2.0 * std::numbers::pi / static_cast<double> (len));
            for (size_t i = 0; i < n; i += len)
            {
                std::complex<double> wn (1.0);
                for (size_t k = 0; k < len / 2; ++k)
                {
                    const auto u = a[i + k], v = a[i + k + len / 2] * wn;
                    a[i + k] = u + v;
                    a[i + k + len / 2] = u - v;
                    wn *= w;
                }
            }
        }
    }

    struct Result
    {
        double aliasDbc = 0.0;      // all aliasing up to 20 kHz, re the fundamental
        double worstDbc = 0.0;      // the loudest single alias
        double harmonicDb = 0.0;    // level of the given harmonic, re the fundamental
    };

    Result measure (Character c, AntiAlias mode, int factor, double freq, double amp, int harmonic = 3)
    {
        const auto rate = fs * factor;
        const auto n = static_cast<size_t> (baseSize * factor);
        const auto bin = std::round (freq * n / rate);   // a whole number of cycles
        const auto f0 = bin * rate / static_cast<double> (n);
        AnalogSaturator s;
        s.prepare (rate, mode);
        const auto settle = static_cast<size_t> (0.5 * rate);
        std::vector<std::complex<double>> x (n);
        for (size_t i = 0; i < settle + n; ++i)
        {
            const auto y = s.process (amp * std::sin (2.0 * std::numbers::pi * f0 * static_cast<double> (i) / rate), c);
            if (i >= settle)
            {
                // 4-term Blackman-Harris: sidelobes under -92 dB.
                const auto t = 2.0 * std::numbers::pi * static_cast<double> (i - settle) / static_cast<double> (n);
                const auto w = 0.35875 - 0.48829 * std::cos (t) + 0.14128 * std::cos (2 * t) - 0.01168 * std::cos (3 * t);
                x[i - settle] = y * w;
            }
        }
        fft (x);

        const auto top = static_cast<size_t> (audibleTop * n / rate);
        std::vector<bool> isHarmonic (top + 1, false);
        constexpr int guard = 5;   // the window's main lobe
        for (int k = 0; k * f0 <= audibleTop + guard * rate / n; ++k)
        {
            const auto centre = static_cast<long> (std::lround (k * bin));
            for (long b = centre - guard; b <= centre + guard; ++b)
                if (b >= 0 && b <= static_cast<long> (top))
                    isHarmonic[(size_t) b] = true;
        }
        auto power = [&] (size_t b) { return std::norm (x[b]); };
        auto band = [&] (long centre)
        {
            double p = 0.0;
            for (long b = centre - guard; b <= centre + guard; ++b)
                if (b >= 0 && b < static_cast<long> (n / 2))
                    p += power ((size_t) b);
            return p;
        };
        const auto fundamental = band (static_cast<long> (bin));
        // Total: every non-harmonic bin. Loudest: the biggest run of
        // non-harmonic bins around a local peak (one alias line's main lobe).
        double alias = 0.0, worst = 1.0e-30;
        for (size_t b = 0; b <= top; ++b)
        {
            if (isHarmonic[b])
                continue;
            alias += power (b);
            const bool peak = (b == 0 || power (b) >= power (b - 1)) && (b == top || power (b) >= power (b + 1));
            if (peak)
            {
                double p = 0.0;
                for (long k = static_cast<long> (b) - guard; k <= static_cast<long> (b) + guard; ++k)
                    if (k >= 0 && k <= static_cast<long> (top) && ! isHarmonic[(size_t) k])
                        p += power ((size_t) k);
                worst = std::max (worst, p);
            }
        }
        Result r;
        r.aliasDbc = 10.0 * std::log10 (std::max (alias, 1.0e-30) / fundamental);
        r.worstDbc = 10.0 * std::log10 (worst / fundamental);
        r.harmonicDb = 10.0 * std::log10 (std::max (band (static_cast<long> (bin * harmonic)), 1.0e-30) / fundamental);
        return r;
    }

    double nanosecondsPerSample (Character c, AntiAlias mode)
    {
        AnalogSaturator s;
        s.prepare (fs, mode);
        constexpr int n = 4'000'000;
        std::vector<double> in (4800);
        for (size_t i = 0; i < in.size(); ++i)
            in[i] = 1.5 * std::sin (2.0 * std::numbers::pi * 1000.0 * static_cast<double> (i) / fs)
                  + 0.3 * std::sin (2.0 * std::numbers::pi * 6100.0 * static_cast<double> (i) / fs);
        volatile double sink = 0.0;
        double acc = 0.0;
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < n; ++i)
            acc += s.process (in[(size_t) (i % 4800)], c);
        const auto stop = std::chrono::steady_clock::now();
        sink = acc;
        (void) sink;
        return std::chrono::duration<double, std::nano> (stop - start).count() / n;
    }
}

int main()
{
    constexpr Character characters[] { Character::tape, Character::tube, Character::iron, Character::clip };
    constexpr AntiAlias modes[] { AntiAlias::off, AntiAlias::adaa1, AntiAlias::adaa2 };

    struct Tone { double freq, amp; const char* label; };
    constexpr Tone tones[] { { 2500.0, 1.0, "2.5 kHz, moderate drive (amp 1.0)" },
                             { 7000.0, 1.0, "7 kHz, moderate drive (amp 1.0)" },
                             { 7000.0, 2.5, "7 kHz, heavy drive (amp 2.5)" },
                             { 11000.0, 2.5, "11 kHz, heavy drive (amp 2.5)" } };
    for (const auto& [freq, amp, label] : tones)
    {
        std::printf ("\n## Aliasing up to 20 kHz, %s: total / loudest single alias, dBc\n\n", label);
        std::printf ("| Character | Mode | 1x | 2x | 4x |\n|---|---|---|---|---|\n");
        for (const auto c : characters)
            for (const auto m : modes)
            {
                std::printf ("| %s | %s |", characterNames[(int) c], modeNames[(int) m]);
                for (const auto f : { 1, 2, 4 })
                {
                    const auto r = measure (c, m, f, freq, amp);
                    std::printf (" %.0f / %.0f |", r.aliasDbc, r.worstDbc);
                }
                std::printf ("\n");
            }
    }

    std::printf ("\n## Harmonic top end: 3rd harmonic of 5 kHz (15 kHz), dB re the 4x Off reference\n\n");
    std::printf ("| Character | Mode | 1x | 2x | 4x |\n|---|---|---|---|---|\n");
    for (const auto c : characters)
    {
        const auto reference = measure (c, AntiAlias::off, 4, 5000.0, 1.5).harmonicDb;
        for (const auto m : modes)
        {
            std::printf ("| %s | %s |", characterNames[(int) c], modeNames[(int) m]);
            for (const auto f : { 1, 2, 4 })
                std::printf (" %+.2f |", measure (c, m, f, 5000.0, 1.5).harmonicDb - reference);
            std::printf ("\n");
        }
    }

    std::printf ("\n## CPU: ns per sample, one saturator channel at the rate it runs at\n\n");
    std::printf ("| Character | Off | ADAA | ADAA 2 |\n|---|---|---|---|\n");
    for (const auto c : characters)
    {
        std::printf ("| %s |", characterNames[(int) c]);
        for (const auto m : modes)
            std::printf (" %.1f |", nanosecondsPerSample (c, m));
        std::printf ("\n");
    }
    return 0;
}

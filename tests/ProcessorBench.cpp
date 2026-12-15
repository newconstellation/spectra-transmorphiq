// Renders the whole processor through a set of scenarios and reports the
// time taken per second of audio (CPU load at the given sample rate).
//
//   tm_bench [output.raw] [scenario number]
//
// With an output path, the rendered audio of every scenario is written there
// as raw 32-bit floats, so two builds can be compared sample for sample.
// Not part of ctest: timing depends on the machine.

#include "PluginProcessor.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <numbers>
#include <vector>

using tmq::TransmorphiqProcessor;

namespace
{
    constexpr double fs = 48000.0;
    constexpr int blockSize = 256;
    constexpr int seconds = 20;

    void set (TransmorphiqProcessor& p, const juce::String& id, float value)
    {
        if (auto* param = p.apvts.getParameter (id))
            param->setValueNotifyingHost (param->convertTo0to1 (value));
        else
            std::fprintf (stderr, "unknown parameter %s\n", id.toRawUTF8());
    }

    struct Scenario
    {
        const char* name;
        std::function<void (TransmorphiqProcessor&)> setup;
        std::function<void (TransmorphiqProcessor&, int block)> automate;  // may be empty
    };

    void shaping (TransmorphiqProcessor& p)
    {
        // Punchy drums-bus settings: every band shaping, one in M|S.
        const float attack[] { 40.0f, 25.0f, 30.0f, 20.0f }, sustain[] { -20.0f, 10.0f, -15.0f, 15.0f };
        for (int b = 0; b < tmq::numBands; ++b)
        {
            set (p, tmq::bandParamId (b, "atk"), attack[b]);
            set (p, tmq::bandParamId (b, "sus"), sustain[b]);
        }
        set (p, "b3_mode", 3.0f);
        set (p, "b3_satk", 50.0f);
    }

    void colour (TransmorphiqProcessor& p, int os)
    {
        set (p, "os", (float) os);
        for (int b = 0; b < tmq::numBands; ++b)
        {
            set (p, tmq::bandParamId (b, "drive"), 6.0f + 2.0f * b);
            set (p, tmq::bandParamId (b, "char"), (float) b);   // Tape, Tube, Iron, Clip
            set (p, tmq::bandParamId (b, "asym"), b % 2 == 0 ? 40.0f : -40.0f);
            set (p, tmq::bandParamId (b, "satmix"), 70.0f);
        }
    }

    void neutral (TransmorphiqProcessor& p)
    {
        for (int b = 0; b < tmq::numBands; ++b)
            set (p, tmq::bandParamId (b, "satmix"), 0.0f);
    }

    std::vector<Scenario> scenarios()
    {
        return {
            { "defaults (2x)", [] (auto&) {}, {} },
            { "defaults (1x)", [] (auto& p) { set (p, "os", 0.0f); }, {} },
            { "neutral, no sat (2x)", neutral, {} },
            { "shaping + colour, 2x", [] (auto& p) { shaping (p); colour (p, 1); }, {} },
            { "shaping + colour, 4x", [] (auto& p) { shaping (p); colour (p, 2); }, {} },
            { "shaping + colour, 1x, ADAA", [] (auto& p) { shaping (p); colour (p, 0); }, {} },
            { "shaping + colour, 1x, ADAA 2", [] (auto& p) { shaping (p); colour (p, 0); set (p, "aa", 2.0f); }, {} },
            { "shaping + colour, 2x, ADAA 2", [] (auto& p) { shaping (p); colour (p, 1); set (p, "aa", 2.0f); }, {} },
            { "shaping + colour, 1x, Off", [] (auto& p) { shaping (p); colour (p, 0); set (p, "aa", 0.0f); }, {} },
            { "everything + lookahead, 4x", [] (auto& p) { shaping (p); colour (p, 2); set (p, "lookahead", 2.0f); set (p, "order", 1.0f); }, {} },
            { "automation sweeps", [] (auto& p) { shaping (p); colour (p, 1); },
              [] (auto& p, int block)
              {
                  const auto t = (float) block / 200.0f;
                  set (p, "xo2", 1000.0f * std::exp2 (std::sin (t)));
                  set (p, "b2_atk", 60.0f * std::sin (1.3f * t));
                  set (p, "drive_all", 6.0f * std::sin (0.5f * t));
                  if (block % 1500 == 750) set (p, "b3_char", 3.0f);
                  if (block % 1500 == 0)   set (p, "b3_char", 1.0f);
              } },
            { "bypassed (everything on)", [] (auto& p) { shaping (p); colour (p, 2); set (p, "bypass", 1.0f); }, {} },
            { "bypass toggling", [] (auto& p) { shaping (p); colour (p, 1); },
              [] (auto& p, int block)
              {
                  if (block % 600 == 300) set (p, "bypass", 1.0f);
                  if (block % 600 == 0)   set (p, "bypass", 0.0f);
              } },
        };
    }
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    std::ofstream out;
    if (argc > 1 && std::string (argv[1]) != "-")
        out.open (argv[1], std::ios::binary);

    const int numBlocks = (int) (seconds * fs) / blockSize;

    // Programme-like input: decorrelated noise plus a few sines, with level changes.
    juce::AudioBuffer<float> source (2, numBlocks * blockSize);
    juce::Random rng (7);
    double lp[2] = { 0, 0 };
    for (int i = 0; i < source.getNumSamples(); ++i)
    {
        const auto env = 0.5 + 0.5 * std::sin (2.0 * std::numbers::pi * 0.25 * i / fs);
        for (int ch = 0; ch < 2; ++ch)
        {
            lp[ch] += 0.05 * ((rng.nextDouble() * 2.0 - 1.0) - lp[ch]);
            const auto tones = 0.3 * std::sin (2.0 * std::numbers::pi * 110.0 * i / fs)
                             + 0.1 * std::sin (2.0 * std::numbers::pi * (ch == 0 ? 2500.0 : 2510.0) * i / fs);
            source.setSample (ch, i, (float) (env * (tones + 0.8 * lp[ch]) + 0.02 * (rng.nextDouble() - 0.5)));
        }
    }

    const int only = argc > 2 ? std::atoi (argv[2]) : -1;
    std::printf ("%-30s %10s %10s\n", "scenario", "ms/s audio", "% of 1 core");
    const auto list = scenarios();
    for (int index = 0; index < (int) list.size(); ++index)
    {
        if (only >= 0 && index != only)
            continue;
        const auto& s = list[(size_t) index];
        TransmorphiqProcessor p;
        s.setup (p);
        p.prepareToPlay (fs, blockSize);

        juce::AudioBuffer<float> buffer (2, blockSize);
        juce::MidiBuffer midi;
        double elapsed = 0.0;
        for (int b = 0; b < numBlocks; ++b)
        {
            if (s.automate)
                s.automate (p, b);
            for (int ch = 0; ch < 2; ++ch)
                buffer.copyFrom (ch, 0, source, ch, b * blockSize, blockSize);

            const auto t0 = std::chrono::steady_clock::now();
            p.processBlock (buffer, midi);
            elapsed += std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();

            if (out.is_open())
                for (int ch = 0; ch < 2; ++ch)
                    out.write (reinterpret_cast<const char*> (buffer.getReadPointer (ch)), blockSize * (std::streamsize) sizeof (float));
        }
        const auto msPerSecond = 1000.0 * elapsed / seconds;
        std::printf ("%-30s %10.2f %10.2f\n", s.name, msPerSecond, msPerSecond / 10.0);
    }
    return 0;
}

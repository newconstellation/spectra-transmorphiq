#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace tmq
{

namespace
{
    constexpr double rampSeconds = 0.02;
    constexpr int stateVersion = 1;

    /** Raises a peak hold the UI resets with exchange(0). */
    void storePeak (std::atomic<float>& peak, float value) noexcept
    {
        auto current = peak.load (std::memory_order_relaxed);
        while (value > current && ! peak.compare_exchange_weak (current, value, std::memory_order_relaxed)) {}
    }

    float peakOf (const float* data, int numSamples) noexcept
    {
        const auto range = juce::FloatVectorOperations::findMinAndMax (data, numSamples);
        return juce::jmax (range.getEnd(), -range.getStart());
    }
}

TransmorphiqProcessor::TransmorphiqProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMS", createParameterLayout())
{
    auto raw = [this] (const char* id) { return apvts.getRawParameterValue (id); };
    inputGain    = raw (ids::inputGain);
    outputGain   = raw (ids::outputGain);
    width        = raw (ids::width);
    mix          = raw (ids::mix);
    oversampling = raw (ids::oversampling);
    antiAliasParam = raw (ids::antiAlias);
    bypassParam  = dynamic_cast<juce::AudioParameterBool*> (apvts.getParameter (ids::bypass));
    crossoverParams = { raw (ids::crossover1), raw (ids::crossover2), raw (ids::crossover3) };
    link         = raw (ids::link);
    lookahead    = raw (ids::lookahead);
    order        = raw (ids::order);
    autoGain     = raw (ids::autoGain);
    driveAll     = raw (ids::driveAll);
    for (int b = 0; b < numBands; ++b)
    {
        auto& p = bandParams[(size_t) b];
        p.on   = apvts.getRawParameterValue (bandParamId (b, ids::on));
        p.mode = apvts.getRawParameterValue (bandParamId (b, ids::mode));
        p.trim = apvts.getRawParameterValue (bandParamId (b, ids::trim));
        p.attack = apvts.getRawParameterValue (bandParamId (b, ids::attack));
        p.sustain = apvts.getRawParameterValue (bandParamId (b, ids::sustain));
        p.sideAttack = apvts.getRawParameterValue (bandParamId (b, ids::sideAttack));
        p.sideSustain = apvts.getRawParameterValue (bandParamId (b, ids::sideSustain));
        p.speed = apvts.getRawParameterValue (bandParamId (b, ids::speed));
        p.drive = apvts.getRawParameterValue (bandParamId (b, ids::drive));
        p.character = apvts.getRawParameterValue (bandParamId (b, ids::character));
        p.asymmetry = apvts.getRawParameterValue (bandParamId (b, ids::asymmetry));
        p.blend = apvts.getRawParameterValue (bandParamId (b, ids::blend));
        p.satMix = apvts.getRawParameterValue (bandParamId (b, ids::satMix));
    }

    using OS = juce::dsp::Oversampling<float>;
    for (size_t design = 0; design < 2; ++design)
        for (size_t i = 0; i < 2; ++i)
        {
            // Not JUCE's integer-latency option: its fractional delay is an
            // interpolator whose delay drifts at high frequencies, which combs
            // against the dry path. See updateLatency() for the exact pad.
            oversamplers[design][i] = std::make_unique<OS> (2, i + 1, OS::filterHalfBandFIREquiripple, design == 0, false);
        }
}

bool TransmorphiqProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::stereo() && out != juce::AudioChannelSet::mono())
        return false;
    return layouts.getMainInputChannelSet() == out;
}

void TransmorphiqProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    currentSampleRate = sampleRate;

    inputGainSmoothed.reset (sampleRate, rampSeconds);
    outputGainSmoothed.reset (sampleRate, rampSeconds);
    widthSmoothed.reset (sampleRate, rampSeconds);
    mixSmoothed.reset (sampleRate, rampSeconds);
    inputGainSmoothed.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (inputGain->load()));
    outputGainSmoothed.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (outputGain->load()));
    widthSmoothed.setCurrentAndTargetValue (width->load() / 100.0f);
    mixSmoothed.setCurrentAndTargetValue (mix->load() / 100.0f);
    bypassSwitch.prepare (sampleRate, bypassParam->get());

    const auto maxBlock = juce::jmax (1, samplesPerBlock);
    dryBuffer.setSize (2, maxBlock);
    mixDryBuffer.setSize (2, maxBlock);

    int maxLatency = 0;
    for (auto& set : oversamplers)
        for (auto& os : set)
        {
            os->initProcessing (static_cast<size_t> (maxBlock));
            os->reset();
            maxLatency = juce::jmax (maxLatency, (int) std::ceil (os->getLatencyInSamples()));
        }
    dryDelay.prepare (maxLatency + lookaheadLatency() + dsp::BandEngine::saturationLatency (1));
    mixDryDelay.prepare (maxLatency + lookaheadLatency() + dsp::BandEngine::saturationLatency (1));
    for (auto& p : mixDryPad)
        p.setOversamplingFactor (1);
    oversampledPad.prepare (4);
    oversamplingIndex = -1;  // force updateLatency() to apply
    lookaheadOn = false;
    suspended = false;

    updateFromParameters();
    updateLatency();
    engine.snapToTargets();
    drySmoother.prepare (sampleRate, currentCrossovers());
    drySmoother.next (dryCoefficients);
    for (auto& ap : dryAllpass)
        ap.reset();
}

dsp::CrossoverFrequencies TransmorphiqProcessor::currentCrossovers() const noexcept
{
    return dsp::CrossoverFrequencies::ordered (crossoverParams[0]->load(), crossoverParams[1]->load(), crossoverParams[2]->load());
}

void TransmorphiqProcessor::updateLatency()
{
    const auto index = juce::jlimit (0, 2, juce::roundToInt (oversampling->load()));
    const auto design = oversamplingFilter.load();
    const auto lookaheadMs = static_cast<double> (lookahead->load());
    const bool wantLookahead = lookaheadMs > 0.0;
    const auto aa = juce::jlimit (0, 2, juce::roundToInt (antiAliasParam->load()));
    const auto aaMode = static_cast<dsp::AnalogSaturator::AntiAlias> (aa);
    const auto factor = 1 << index;
    const auto engineRate = currentSampleRate * factor;

    // Lookahead: while on, the band audio waits a fixed 5 ms (reported as
    // latency) and the detectors read (5 ms - lookahead) earlier, so moving
    // the lookahead time changes neither the latency nor the audio.
    auto setEngineDelays = [&]
    {
        const auto audio = wantLookahead ? lookaheadLatency() * factor : 0;
        engine.setDelays (audio, audio - juce::roundToInt (lookaheadMs * 0.001 * engineRate));
    };

    if (index == oversamplingIndex && design == activeFilter && wantLookahead == lookaheadOn && aa == antiAliasIndex)
    {
        setEngineDelays();
        return;
    }

    oversamplingIndex = index;
    antiAliasIndex = aa;
    activeFilter = design;
    lookaheadOn = wantLookahead;
    // The filters' latency can end in a fraction of a base-rate sample (4x
    // max quality: 59.5). That fraction is a whole number of oversampled
    // samples, so an integer delay at the oversampled rate pads it out
    // exactly, and the dry path stays an integer delay.
    int latency = 0, pad = 0;
    if (index > 0)
    {
        const auto raw = static_cast<double> (oversampler().getLatencyInSamples());
        latency = static_cast<int> (std::ceil (raw - 1.0e-6));
        pad = juce::roundToInt ((latency - raw) * factor);
        jassert (std::abs ((latency - raw) * factor - pad) < 1.0e-3);
        oversampler().reset();
    }
    oversampledPad.setDelay (pad);
    oversampledPad.reset();
    // The engine runs at the oversampled rate: its filters start over.
    engine.prepare (engineRate, lookaheadLatency() * 4, factor, aaMode);
    setEngineDelays();
    // Every band's saturator pads its anti-aliasing delay to whole base-rate samples.
    latency += dsp::BandEngine::saturationLatency (factor);
    if (lookaheadOn)
        latency += lookaheadLatency();
    dryDelay.setDelay (latency);
    // At 1x with first-order ADAA the wet path's last 2 samples are two
    // allpasses (half-sample + 1.5-sample Thiran): the Mix's dry side runs
    // the same. Every other combination is whole samples.
    mixDryThiran = factor == 1 && aaMode == dsp::AnalogSaturator::AntiAlias::adaa1;
    mixDryDelay.setDelay (latency - (mixDryThiran ? dsp::BandEngine::saturationLatency (1) : 0));
    resetMixDry();
    setLatencySamples (latency);
    bypassSwitch.setLatency (latency);
}

int TransmorphiqProcessor::lookaheadLatency() const noexcept
{
    return static_cast<int> (std::ceil (dsp::TransientShaper::maxLookaheadMs * 0.001 * currentSampleRate));
}

void TransmorphiqProcessor::reset()
{
    for (auto& set : oversamplers)
        for (auto& os : set)
            os->reset();
    dryDelay.reset();
    oversampledPad.reset();
    engine.reset();
    for (auto& ap : dryAllpass)
        ap.reset();
}

void TransmorphiqProcessor::updateFromParameters() noexcept
{
    const auto xo = currentCrossovers();
    engine.setCrossovers (xo);
    drySmoother.setTarget (xo);
    const bool linked = link->load() > 0.5f;
    for (int b = 0; b < numBands; ++b)
    {
        const auto& p = bandParams[(size_t) b];
        const bool on = p.on->load() > 0.5f;
        const auto mode = static_cast<dsp::BandEngine::Mode> (juce::jlimit (0, 3, juce::roundToInt (p.mode->load())));
        engine.setBand (b, { on, mode, static_cast<double> (p.trim->load()) });

        using T = dsp::TransientShaper;
        T::Settings t;
        if (on)
        {
            t.attack = p.attack->load() / 100.0;
            t.sustain = p.sustain->load() / 100.0;
            // Separate Side settings only in M/S split; otherwise Side follows Mid.
            const bool split = mode == dsp::BandEngine::Mode::split;
            t.sideAttack = split ? p.sideAttack->load() / 100.0 : t.attack;
            t.sideSustain = split ? p.sideSustain->load() / 100.0 : t.sustain;
        }
        t.speed = p.speed->load();
        t.link = linked;
        t.channels = mode == dsp::BandEngine::Mode::mid ? T::Channels::mid
                   : mode == dsp::BandEngine::Mode::side ? T::Channels::side : T::Channels::both;
        engine.setShaper (b, t);

        // Saturation: Stereo bands saturate Left/Right, the others Mid/Side.
        // An off band passes clean (same latency).
        using S = dsp::BandSaturator;
        S::Settings s;
        s.driveDb = static_cast<double> (p.drive->load() + driveAll->load());
        s.character = static_cast<S::Character> (juce::jlimit (0, 3, juce::roundToInt (p.character->load())));
        s.asymmetry = p.asymmetry->load() / 100.0;
        s.harmonicsOnly = juce::roundToInt (p.blend->load()) == static_cast<int> (Blend::harmonics);
        s.mix = on ? p.satMix->load() / 100.0 : 0.0;
        s.autoGain = autoGain->load() > 0.5f;
        s.domain = mode == dsp::BandEngine::Mode::stereo ? S::Domain::leftRight : S::Domain::midSide;
        s.applies = { mode != dsp::BandEngine::Mode::side, mode != dsp::BandEngine::Mode::mid };
        engine.setSaturation (b, s);
    }
    engine.setOrder (juce::roundToInt (order->load()) == static_cast<int> (Order::saturationThenTransient)
                         ? dsp::BandEngine::Order::saturationFirst : dsp::BandEngine::Order::transientFirst);
    engine.setSolo (soloBand.load());

    inputGainSmoothed.setTargetValue (juce::Decibels::decibelsToGain (inputGain->load()));
    outputGainSmoothed.setTargetValue (juce::Decibels::decibelsToGain (outputGain->load()));
    widthSmoothed.setTargetValue (width->load() / 100.0f);
    mixSmoothed.setTargetValue (mix->load() / 100.0f);
    bypassSwitch.setBypassed (bypassParam->get());
}

void TransmorphiqProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    const auto numIn = getTotalNumInputChannels();
    for (auto ch = numIn; ch < getTotalNumOutputChannels(); ++ch)
        buffer.clear (ch, 0, buffer.getNumSamples());

    const auto numChannels = juce::jmin (numIn, 2);
    if (numChannels == 0 || buffer.getNumSamples() == 0)
        return;

    updateFromParameters();
    updateLatency();

    const bool stereo = numChannels == 2;
    const auto chunkSize = dryBuffer.getNumSamples();

    // Fully bypassed: the output is the delayed dry signal, so skip the
    // processing. On the way back it restarts from clean state while the
    // output is muted (see BypassSwitch), so its settling is never heard.
    if (bypassSwitch.isFullyBypassed())
    {
        processBypassed (buffer, numChannels);
        return;
    }
    if (suspended)
    {
        resetProcessingPath();
        bypassSwitch.processingRestarted();
        suspended = false;
    }

    // Hosts may send a bigger block than promised: work in chunks, never allocate.
    for (int start = 0; start < buffer.getNumSamples(); start += chunkSize)
    {
        const auto n = juce::jmin (chunkSize, buffer.getNumSamples() - start);
        float* left = buffer.getWritePointer (0, start);
        float* right = stereo ? buffer.getWritePointer (1, start) : nullptr;

        for (int ch = 0; ch < numChannels; ++ch)
            dryBuffer.copyFrom (ch, 0, buffer, ch, start, n);

        // Input gain, then encode to Mid/Side in place (left = Mid, right = Side).
        float inPeakL = 0.0f, inPeakR = 0.0f;
        for (int i = 0; i < n; ++i)
        {
            const auto g = inputGainSmoothed.getNextValue();
            left[i] *= g;
            inPeakL = juce::jmax (inPeakL, std::abs (left[i]));
            if (stereo)
            {
                right[i] *= g;
                inPeakR = juce::jmax (inPeakR, std::abs (right[i]));
                const auto l = left[i], r = right[i];
                left[i] = 0.5f * (l + r);
                right[i] = 0.5f * (l - r);
            }
        }
        storePeak (inputPeaks[0], inPeakL);
        storePeak (inputPeaks[1], stereo ? inPeakR : inPeakL);

        processWet (left, right, n);
        collectTelemetry();

        // Width and decode back to L/R.
        if (stereo)
        {
            for (int i = 0; i < n; ++i)
            {
                const auto m = left[i], s = right[i] * widthSmoothed.getNextValue();
                left[i] = m + s;
                right[i] = m - s;
            }
        }
        else
        {
            widthSmoothed.skip (n);
        }

        // Global mix against the (latency-aligned) dry input, output trim,
        // and the bypass dip.
        for (int ch = 0; ch < numChannels; ++ch)
        {
            mixDryBuffer.copyFrom (ch, 0, dryBuffer, ch, 0, n);
            mixDryDelay.process (ch, mixDryBuffer.getWritePointer (ch), n);
            if (mixDryThiran)
            {
                auto* d = mixDryBuffer.getWritePointer (ch);
                auto& half = mixDryHalf[(size_t) ch];
                auto& pad = mixDryPad[(size_t) ch];
                for (int i = 0; i < n; ++i)
                    d[i] = static_cast<float> (pad.process (half.process (d[i])));
            }
            dryDelay.process (ch, dryBuffer.getWritePointer (ch), n);
        }
        const float* dryL = dryBuffer.getReadPointer (0);
        const float* dryR = stereo ? dryBuffer.getReadPointer (1) : nullptr;
        const float* mixDryInL = mixDryBuffer.getReadPointer (0);
        const float* mixDryInR = stereo ? mixDryBuffer.getReadPointer (1) : nullptr;

        float outPeakL = 0.0f, outPeakR = 0.0f;
        for (int i = 0; i < n; ++i)
        {
            const auto wetAmount = mixSmoothed.getNextValue();
            const auto out = outputGainSmoothed.getNextValue();
            float wet, dry;
            bypassSwitch.next (wet, dry);

            // The Mix's dry side passes the crossover's allpass, so it is in
            // phase with the summed bands (no comb at the crossovers). The
            // bypass dry side stays the plain delayed input.
            drySmoother.next (dryCoefficients);
            const auto mixDryL = static_cast<float> (dryAllpass[0].process (mixDryInL[i], dryCoefficients));
            const auto mixDryR = stereo ? static_cast<float> (dryAllpass[1].process (mixDryInR[i], dryCoefficients)) : 0.0f;
            auto blend = [wetAmount] (float w, float d) { return d + wetAmount * (w - d); };
            left[i] = wet * blend (left[i], mixDryL) * out + dry * dryL[i];
            outPeakL = juce::jmax (outPeakL, std::abs (left[i]));
            if (stereo)
            {
                right[i] = wet * blend (right[i], mixDryR) * out + dry * dryR[i];
                outPeakR = juce::jmax (outPeakR, std::abs (right[i]));
            }
        }
        storePeak (outputPeaks[0], outPeakL);
        storePeak (outputPeaks[1], stereo ? outPeakR : outPeakL);
        pushAnalyzer (left, right, n);
    }

    for (int b = 0; b < numBands; ++b)
        for (int ch = 0; ch < 2; ++ch)
            transientGainDb[(size_t) (b * 2 + ch)].store (static_cast<float> (engine.shaperGainDb (b, ch)), std::memory_order_relaxed);
}

void TransmorphiqProcessor::processWet (float* mid, float* side, int numSamples) noexcept
{
    if (oversamplingIndex == 0)
    {
        engine.process (mid, side, numSamples);
        return;
    }

    float* channels[2] = { mid, side };
    juce::dsp::AudioBlock<float> block (channels, side != nullptr ? 2u : 1u, static_cast<size_t> (numSamples));
    auto& os = oversampler();
    auto up = os.processSamplesUp (block);
    for (size_t ch = 0; ch < up.getNumChannels(); ++ch)
        oversampledPad.process (static_cast<int> (ch), up.getChannelPointer (ch), static_cast<int> (up.getNumSamples()));
    engine.process (up.getChannelPointer (0), up.getNumChannels() > 1 ? up.getChannelPointer (1) : nullptr,
                    static_cast<int> (up.getNumSamples()));
    os.processSamplesDown (block);
}

void TransmorphiqProcessor::collectTelemetry() noexcept
{
    const dsp::BandEngine::TraceFrame* frames = nullptr;
    const auto count = engine.takeTraceFrames (frames);
    auto pos = traceWrite.load (std::memory_order_relaxed);
    for (int f = 0; f < count; ++f, ++pos)
        for (int b = 0; b < numBands; ++b)
            for (int ch = 0; ch < 2; ++ch)
                trace[(size_t) (((b * 2 + ch) * traceLength) + (pos & (traceLength - 1)))]
                    .store (frames[f].db[(size_t) b][(size_t) ch], std::memory_order_relaxed);
    traceWrite.store (pos, std::memory_order_release);

    for (int b = 0; b < numBands; ++b)
        storePeak (saturatorPeaks[(size_t) b], engine.takeSaturatorInputPeak (b));
}

void TransmorphiqProcessor::pushAnalyzer (const float* left, const float* right, int numSamples) noexcept
{
    // Drop samples when the editor isn't reading: the FIFO never blocks or allocates.
    const auto scope = analyzerFifo.write (juce::jmin (numSamples, analyzerFifo.getFreeSpace()));
    auto write = [&] (int start, int size, int offset)
    {
        for (int i = 0; i < size; ++i)
        {
            const auto s = offset + i;
            analyzerData[static_cast<size_t> (start + i)] = right != nullptr ? 0.5f * (left[s] + right[s]) : left[s];
        }
    };
    write (scope.startIndex1, scope.blockSize1, 0);
    write (scope.startIndex2, scope.blockSize2, scope.blockSize1);
}

int TransmorphiqProcessor::readAnalyzer (float* dest, int maxSamples) noexcept
{
    const auto scope = analyzerFifo.read (juce::jmin (maxSamples, analyzerFifo.getNumReady()));
    std::copy_n (analyzerData.data() + scope.startIndex1, scope.blockSize1, dest);
    std::copy_n (analyzerData.data() + scope.startIndex2, scope.blockSize2, dest + scope.blockSize1);
    return scope.blockSize1 + scope.blockSize2;
}

void TransmorphiqProcessor::resetProcessingPath() noexcept
{
    // Everything but the dry path, which kept running while bypassed.
    if (oversamplingIndex > 0)
        oversampler().reset();
    oversampledPad.reset();
    engine.reset();
    engine.snapToTargets();
    drySmoother.snap();
    for (auto& ap : dryAllpass)
        ap.reset();
    resetMixDry();
}

void TransmorphiqProcessor::resetMixDry() noexcept
{
    mixDryDelay.reset();
    for (auto& h : mixDryHalf)
        h.reset();
    for (auto& p : mixDryPad)
        p.reset();
}

void TransmorphiqProcessor::processBypassed (juce::AudioBuffer<float>& buffer, int numChannels) noexcept
{
    suspended = true;
    const auto numSamples = buffer.getNumSamples();

    // The input meter shows the input after the input gain, as when processing.
    const auto inGain = inputGainSmoothed.getCurrentValue();
    const auto inL = peakOf (buffer.getReadPointer (0), numSamples);
    const auto inR = numChannels > 1 ? peakOf (buffer.getReadPointer (1), numSamples) : inL;
    storePeak (inputPeaks[0], inL * inGain);
    storePeak (inputPeaks[1], inR * inGain);

    // Keep the smoothers in step with the parameters.
    inputGainSmoothed.skip (numSamples);
    outputGainSmoothed.skip (numSamples);
    widthSmoothed.skip (numSamples);
    mixSmoothed.skip (numSamples);

    for (int ch = 0; ch < numChannels; ++ch)
        dryDelay.process (ch, buffer.getWritePointer (ch), numSamples);

    const auto outL = peakOf (buffer.getReadPointer (0), numSamples);
    storePeak (outputPeaks[0], outL);
    storePeak (outputPeaks[1], numChannels > 1 ? peakOf (buffer.getReadPointer (1), numSamples) : outL);
    pushAnalyzer (buffer.getReadPointer (0), numChannels > 1 ? buffer.getReadPointer (1) : nullptr, numSamples);

    // The gain trace keeps scrolling (at 0 dB) while bypassed.
    bypassTraceSamples += numSamples;
    const auto hop = juce::jmax (1, juce::roundToInt (traceStepSeconds * currentSampleRate));
    auto pos = traceWrite.load (std::memory_order_relaxed);
    for (; bypassTraceSamples >= hop; bypassTraceSamples -= hop, ++pos)
        for (int i = 0; i < numBands * 2; ++i)
            trace[(size_t) (i * traceLength + (pos & (traceLength - 1)))].store (0.0f, std::memory_order_relaxed);
    traceWrite.store (pos, std::memory_order_release);
}

juce::AudioProcessorEditor* TransmorphiqProcessor::createEditor()
{
    return new TransmorphiqEditor (*this);
}

void TransmorphiqProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    state.setProperty ("stateVersion", stateVersion, nullptr);
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void TransmorphiqProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    // stateVersion is kept in the tree so later versions can migrate old sessions here.
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

} // namespace tmq

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new tmq::TransmorphiqProcessor();
}

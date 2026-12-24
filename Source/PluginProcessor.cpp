#include "PluginProcessor.h"
#include "PluginEditor.h"

using APVTS = juce::AudioProcessorValueTreeState;

// Output Trim range: wide enough below 0 to absorb the whole Input Trim range (+24 dB) from 0 dB
static constexpr float kOutMin = -24.0f, kOutMax = 12.0f;

APVTS::ParameterLayout LustreAudioProcessor::createLayout()
{
    using namespace juce;
    std::vector<std::unique_ptr<RangedAudioParameter>> p;

    auto dbAttr = AudioParameterFloatAttributes().withLabel ("dB")
        .withStringFromValueFunction ([] (float v, int) { return (v > 0 ? "+" : "") + String (v, 1) + " dB"; });
    auto pctAttr = AudioParameterFloatAttributes().withLabel ("%")
        .withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v)) + " %"; });
    // 31-detent pots: 0..30 steps
    auto detentAttr = AudioParameterFloatAttributes()
        .withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v)); });

    p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { ParamIDs::input, 1 }, "Input Trim",
        NormalisableRange<float> (-12.0f, 24.0f, 0.1f), 0.0f, dbAttr));
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamIDs::autoGain, 1 }, "Auto Gain", true));
    // Cashmere: Red and/or Blue, each with its own amount (0..30), optionally linked. DRIVE
    // (ID "harmonics") adds harmonics on top and sets the Zener's intensity. Where the starting
    // points came from: Voicings.h.
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamIDs::redOn, 1 }, "Red On", true));
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamIDs::blueOn, 1 }, "Blue On", false));
    p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { ParamIDs::red, 1 }, "Red",
        NormalisableRange<float> (0.0f, 30.0f, 1.0f), 15.0f, detentAttr));
    p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { ParamIDs::blue, 1 }, "Blue",
        NormalisableRange<float> (0.0f, 30.0f, 1.0f), 15.0f, detentAttr));
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamIDs::link, 1 }, "Link Red/Blue", false));
    p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { ParamIDs::harmonics, 1 }, "Drive",
        NormalisableRange<float> (0.0f, 30.0f, 1.0f), 0.0f, detentAttr));
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamIDs::zener, 1 }, "Crystal Drive", false));
    p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { ParamIDs::output, 1 }, "Output Trim",
        NormalisableRange<float> (kOutMin, kOutMax, 0.1f), 0.0f, dbAttr));
    p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { ParamIDs::mix, 1 }, "Blend",
        NormalisableRange<float> (0.0f, 100.0f, 0.1f), 100.0f, pctAttr));
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ParamIDs::oversample, 1 }, "Oversampling",
        StringArray { "2x", "4x", "8x" }, 1));   // 4x for new instances since 3.1.1; saved states carry their own
    // Mono: L and R are summed, (L+R)/2, before anything else (the Blend's dry path is mono too)
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamIDs::mono, 1 }, "Mono", false));
    // Channel Tolerance: fixed small differences between left and right, like two real units
    // (off for sessions saved before it existed; neutral while Mono is on)
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamIDs::tolerance, 1 }, "Channel Tolerance", true));
    // Bias Memory: loud bass holds back the 2nd harmonic for about a second
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamIDs::biasMemory, 1 }, "Bias Memory", false));
    // Loudness Match: keeps the output as loud as the input (slow, K-weighted)
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamIDs::loudMatch, 1 }, "Loudness Match", false));

    // Calibration: which dBFS level is 0 VU. Moves where the saturation starts, not the level.
    // Not automatable: it's a setup choice.
    p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { ParamIDs::calibration, 1 }, "Calibration",
        NormalisableRange<float> (-30.0f, -10.0f, 1.0f), kCalNeutral,
        AudioParameterFloatAttributes().withLabel ("dBFS").withAutomatable (false)
            .withStringFromValueFunction ([] (float v, int) { return "0 VU = " + String (roundToInt (v)) + " dBFS"; })
            .withValueFromStringFunction ([] (const String& t)   // "0 VU = -24 dBFS" or just "-24"
                { return (t.contains ("=") ? t.fromFirstOccurrenceOf ("=", false, false) : t).trim().getFloatValue(); })));

    // Depth (3.2.0): Red keeps its colour in quiet passages, plus the air effect in the highs (RedDepth.h).
    // Off by default, so sessions saved before it existed sound the same.
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamIDs::depth, 1 }, "Depth", false));

    return { p.begin(), p.end() };
}

LustreAudioProcessor::LustreAudioProcessor()
    : AudioProcessor (BusesProperties()
                        .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                        .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "LustreTX", createLayout())
{
    pInput = apvts.getRawParameterValue (ParamIDs::input);
    pAuto = apvts.getRawParameterValue (ParamIDs::autoGain);
    pRedOn = apvts.getRawParameterValue (ParamIDs::redOn);
    pBlueOn = apvts.getRawParameterValue (ParamIDs::blueOn);
    pLink = apvts.getRawParameterValue (ParamIDs::link);
    pRed = apvts.getRawParameterValue (ParamIDs::red);
    pBlue = apvts.getRawParameterValue (ParamIDs::blue);
    pHarm = apvts.getRawParameterValue (ParamIDs::harmonics);
    pZener = apvts.getRawParameterValue (ParamIDs::zener);
    pOutput = apvts.getRawParameterValue (ParamIDs::output);
    pMix = apvts.getRawParameterValue (ParamIDs::mix);
    pOs = apvts.getRawParameterValue (ParamIDs::oversample);
    pMono = apvts.getRawParameterValue (ParamIDs::mono);
    pTol = apvts.getRawParameterValue (ParamIDs::tolerance);
    pMem = apvts.getRawParameterValue (ParamIDs::biasMemory);
    pLoud = apvts.getRawParameterValue (ParamIDs::loudMatch);
    pCal = apvts.getRawParameterValue (ParamIDs::calibration);
    pDepth = apvts.getRawParameterValue (ParamIDs::depth);
    trims.store ({ pInput->load(), pOutput->load() });
    apvts.addParameterListener (ParamIDs::input, this);
    apvts.addParameterListener (ParamIDs::output, this);
    uiImagesKeepAlive = std::make_shared<juce::SharedResourcePointer<UiImages>>();
    startTimerHz (50);   // Auto Gain's link follows host changes of the Input Trim at this rate
}

LustreAudioProcessor::~LustreAudioProcessor()
{
    stopTimer();
    apvts.removeParameterListener (ParamIDs::input, this);
    apvts.removeParameterListener (ParamIDs::output, this);
}

bool LustreAudioProcessor::updateOptions()
{
    const bool mono = pMono->load() > 0.5f;
    engine.setChannelTolerance (pTol->load() > 0.5f && ! mono);
    engine.setBiasMemory (pMem->load() > 0.5f);
    return mono;
}

bool LustreAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo()) return false;
    return out == layouts.getMainInputChannelSet();
}

void LustreAudioProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    const int nch = juce::jmax (1, getTotalNumOutputChannels());
    preparedBlock = juce::jmax (1, samplesPerBlock);
    engine.setVoicing (currentVoicing());
    engine.setOversamplingIndex ((int) pOs->load());
    updateOptions();
    engine.prepare (sampleRate, preparedBlock, nch);

    // K-weighting (ITU-R BS.1770 stage 1 shelf + stage 2 high-pass), designed for this rate
    {
        const double pi = juce::MathConstants<double>::pi;
        double w = 2 * pi * 1681.974450955533 / sampleRate, A = std::pow (10.0, 3.999843853973347 / 40.0);
        double al = std::sin (w) / (2 * 0.7071752369554196), cw = std::cos (w), sA = 2 * std::sqrt (A) * al;
        for (auto* k : { &kIn, &kOut })
            for (auto& f : *k)
            {
                f.shelf.setCoeffs (A * ((A + 1) + (A - 1) * cw + sA), -2 * A * ((A - 1) + (A + 1) * cw), A * ((A + 1) + (A - 1) * cw - sA),
                                   (A + 1) - (A - 1) * cw + sA, 2 * ((A - 1) - (A + 1) * cw), (A + 1) - (A - 1) * cw - sA);
                f.shelf.reset();
            }
        w = 2 * pi * 38.13547087602444 / sampleRate; al = std::sin (w) / (2 * 0.5003270373238773); cw = std::cos (w);
        for (auto* k : { &kIn, &kOut })
            for (auto& f : *k)
            {
                f.hpf.setCoeffs ((1 + cw) / 2, -(1 + cw), (1 + cw) / 2, 1 + al, -2 * cw, 1 - al);
                f.hpf.reset();
            }
        loudIn = loudOut = 0.0; loudGain = 1.0;
        loudAmount.reset (sampleRate, 0.2);
        loudAmount.setCurrentAndTargetValue (pLoud->load() > 0.5f ? 1.0f : 0.0f);
    }

    for (int p = 0; p < lustre::CashmereEngine::kNumPaths; ++p)
    {
        if (! engine.isBuilt (p)) continue;
        auto& d = dryLines[(size_t) p];
        d.prepare ({ sampleRate, (juce::uint32) preparedBlock, (juce::uint32) nch });
        d.setMaximumDelayInSamples (juce::roundToInt (engine.getLatency()) + 2);
        d.setDelay ((float) engine.getPathLatency (p));
        d.reset();
    }
    dryBuf.setSize (lustre::CashmereEngine::kNumPaths * 2, preparedBlock, false, false, true);
    bypassDelay.prepare ({ sampleRate, (juce::uint32) preparedBlock, (juce::uint32) nch });
    bypassDelay.setMaximumDelayInSamples (juce::roundToInt (engine.getLatency()) + 2);
    bypassDelay.reset();
    bypassBuf.setSize (2, preparedBlock, false, false, true);
    bypassAmount.reset (sampleRate, 0.02);   // 20 ms fade in and out of bypass
    for (auto* v : { &dryVol, &wetVol }) v->reset (sampleRate, 0.05);
    for (auto* gain : { &inGain, &outGain, &calGain }) gain->reset (sampleRate, 0.03);
    calRamp.assign ((size_t) preparedBlock, 1.0f);
    monoAmount.reset (sampleRate, 0.02);
    initialiseRamps();
    const int delay = juce::roundToInt (engine.getLatency());
    bypassDelay.setDelay ((float) delay);
    setLatencySamples (delay);
}

void LustreAudioProcessor::initialiseRamps()
{
    firstBlock = true;
    scopeStart = scopeEnd.load();
    inPeakMax = 0;
    for (int c = 0; c < 2; ++c)
    {
        inPeak[c] = 0;
        outPeak[c] = 0;
        led[c] = 0;
    }
    const float mix = pMix->load() / 100.0f;
    dryVol.setCurrentAndTargetValue (2.0f * juce::jmin (0.5f, 1.0f - mix));
    wetVol.setCurrentAndTargetValue (2.0f * juce::jmin (0.5f, mix));
    calGain.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (calibrationDriveDb()));
    const auto levels = trims.load();
    inGain.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (levels.input));
    outGain.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (levels.output));
    monoAmount.setCurrentAndTargetValue (pMono->load() > 0.5f ? 1.0f : 0.0f);
}

void LustreAudioProcessor::reset()
{
    if (preparedBlock == 0) return;
    engine.setVoicing (currentVoicing());
    updateOptions();
    engine.setOversamplingIndex ((int) pOs->load(), true);
    for (int i = 0; i < lustre::CashmereEngine::kNumPaths; ++i)
        if (engine.isBuilt (i)) dryLines[(size_t) i].reset();
    bypassDelay.reset();
    for (auto* bank : { &kIn, &kOut })
        for (auto& f : *bank)
        {
            f.shelf.reset();
            f.hpf.reset();
        }
    loudIn = loudOut = 0.0;
    loudGain = 1.0;
    loudAmount.setCurrentAndTargetValue (pLoud->load() > 0.5f ? 1.0f : 0.0f);
    initialiseRamps();
}

void LustreAudioProcessor::process (juce::AudioBuffer<float>& buffer, bool bypassed)
{
    const int n = buffer.getNumSamples();
    if (n == 0 || preparedBlock == 0) return;
    juce::ScopedNoDenormals noDenormals;
    for (int c = getTotalNumInputChannels(); c < buffer.getNumChannels(); ++c) buffer.clear (c, 0, n);

    if (firstBlock)
    {
        bypassAmount.setCurrentAndTargetValue (bypassed ? 1.0f : 0.0f);
        firstBlock = false;
    }

    if (n <= preparedBlock)
    {
        processChunk (buffer, bypassed);
        return;
    }

    for (int start = 0; start < n;)
    {
        const int length = juce::jmin (preparedBlock, n - start);
        juce::AudioBuffer<float> part (buffer.getArrayOfWritePointers(), buffer.getNumChannels(), start, length);
        processChunk (part, bypassed);
        start += length;
    }
}

void LustreAudioProcessor::processChunk (juce::AudioBuffer<float>& buffer, bool bypassed)
{
    const int numCh = juce::jmin (getTotalNumOutputChannels(), 2);
    const int n = buffer.getNumSamples();
    // Non-finite input (a broken upstream plugin) becomes silence before it reaches any filter
    // or delay state; the engine also resets itself if its own output is ever non-finite.
    for (int c = 0; c < numCh; ++c)
    {
        float* x = buffer.getWritePointer (c);
        for (int i = 0; i < n; ++i)
            if (! std::isfinite (x[i])) x[i] = 0.0f;
    }

    // Keep bypass primed so either transition can start immediately.
    for (int c = 0; c < numCh; ++c)
    {
        const float* x = buffer.getReadPointer (c);
        float* d = bypassBuf.getWritePointer (c);
        for (int i = 0; i < n; ++i) { bypassDelay.pushSample (c, x[i]); d[i] = bypassDelay.popSample (c); }
    }
    bypassAmount.setTargetValue (bypassed ? 1.0f : 0.0f);

    processActive (buffer);

    if (bypassAmount.isSmoothing() || bypassAmount.getTargetValue() > 0.0f)
    {
        for (int i = 0; i < n; ++i)
        {
            const float a = bypassAmount.getNextValue();
            for (int c = 0; c < numCh; ++c)
            {
                float* y = buffer.getWritePointer (c);
                y[i] = a >= 1.0f ? bypassBuf.getSample (c, i) : y[i] + a * (bypassBuf.getSample (c, i) - y[i]);
            }
        }
        for (int c = 0; c < juce::jmin (2, numCh); ++c)
            outPeak[c].store (buffer.getMagnitude (c, 0, n));
        if (numCh == 1) outPeak[1].store (outPeak[0].load());
    }
    else
        bypassAmount.skip (n);
}

void LustreAudioProcessor::processActive (juce::AudioBuffer<float>& buffer)
{
    const int numCh = juce::jmin (getTotalNumOutputChannels(), 2);
    const int n = buffer.getNumSamples();

    engine.setOversamplingIndex ((int) pOs->load());
    const bool mono = updateOptions();
    engine.setVoicing (currentVoicing());
    const bool analyse = analysisOpen.load (std::memory_order_relaxed);
    engine.setAnalysis (analyse);

    const auto levels = trims.load();
    inGain.setTargetValue (juce::Decibels::decibelsToGain (levels.input));
    outGain.setTargetValue (juce::Decibels::decibelsToGain (levels.output));
    const float mix = juce::jlimit (0.0f, 1.0f, pMix->load() / 100.0f);
    dryVol.setTargetValue (2.0f * juce::jmin (0.5f, 1.0f - mix));
    wetVol.setTargetValue (2.0f * juce::jmin (0.5f, mix));

    // Mono: crossfade each channel towards (L+R)/2 (also feeds the Blend's dry path)
    monoAmount.setTargetValue (mono ? 1.0f : 0.0f);
    if (numCh >= 2 && (monoAmount.isSmoothing() || monoAmount.getTargetValue() > 0.0f))
    {
        float* l = buffer.getWritePointer (0);
        float* r = buffer.getWritePointer (1);
        for (int i = 0; i < n; ++i)
        {
            const float a = monoAmount.getNextValue(), m = 0.5f * (l[i] + r[i]);
            l[i] += a * (m - l[i]);
            r[i] += a * (m - r[i]);
        }
    }
    else
        monoAmount.skip (n);

    juce::dsp::AudioBlock<float> block (buffer.getArrayOfWritePointers(), (size_t) numCh, (size_t) n);

    // Loudness Match, input side: K-weighted power of what comes in (before the trim)
    double pIn = 0.0;
    for (int c = 0; c < numCh; ++c)
    {
        const float* x = buffer.getReadPointer (c);
        for (int i = 0; i < n; ++i) { const double v = kIn[(size_t) c].process (x[i]); pIn += v * v; }
    }

    // Input trim (+ input LED metering after the trim)
    for (int i = 0; i < n; ++i)
    {
        const float g = inGain.getNextValue();
        for (int c = 0; c < numCh; ++c) buffer.getWritePointer (c)[i] *= g;
    }
    // Blend's dry taps, after the input trim (the output trim then sets the level of dry and wet
    // alike, so Auto Gain keeps the Blend balanced), one per path (all kept running so any of them can be faded in)
    for (int p = 0; p < lustre::CashmereEngine::kNumPaths; ++p)
        for (int c = 0; c < numCh && engine.isBuilt (p); ++c)
        {
            auto& d = dryLines[(size_t) p];
            const float* x = buffer.getReadPointer (c);
            float* out = dryBuf.getWritePointer (p * 2 + c);
            for (int i = 0; i < n; ++i) { d.pushSample (c, x[i]); out[i] = d.popSample (c); }
        }
    for (int c = 0; c < juce::jmin (2, numCh); ++c)
        inPeak[c].store (buffer.getMagnitude (c, 0, n));
    {
        const float pk = juce::jmax (inPeak[0].load(), numCh > 1 ? inPeak[1].load() : 0.0f);
        if (pk > inPeakMax.load (std::memory_order_relaxed)) inPeakMax.store (pk, std::memory_order_relaxed);
    }

    // Calibration: into the engine hotter (or cooler), back out by the inverse
    calGain.setTargetValue (juce::Decibels::decibelsToGain (calibrationDriveDb()));
    const bool calibrated = calGain.isSmoothing() || std::abs (calGain.getTargetValue() - 1.0f) > 1.0e-6f;
    if (calibrated)
        for (int i = 0; i < n; ++i)
        {
            const float g = calRamp[(size_t) i] = calGain.getNextValue();
            for (int c = 0; c < numCh; ++c) buffer.getWritePointer (c)[i] *= g;
        }
    else
        calGain.skip (n);

    engine.process (block);
    for (int c = 0; c < 2; ++c) led[c] = engine.getDriveLed (c);

    if (calibrated)
        for (int i = 0; i < n; ++i)
        {
            const float g = 1.0f / calRamp[(size_t) i];
            for (int c = 0; c < numCh; ++c) buffer.getWritePointer (c)[i] *= g;
        }

    // Harmonics drawer: the clean twin and what the saturation added, both mono, measured right
    // here, after the input trim and the Cashmere / Zener and before Blend, output trim and
    // Match, so none of those move the picture (only what changes the drive does)
    if (analyse)
    {
        const float k = 1.0f / (float) juce::jmax (1, numCh);
        const auto start = scopeEnd.load();
        scopeReserved = start + (uint64_t) n;
        for (int i = 0; i < n; ++i)
        {
            float cl = 0.0f, ad = 0.0f;
            for (int c = 0; c < numCh; ++c) { cl += engine.getClean (c)[i]; ad += engine.getResidual (c)[i]; }
            const float g = calibrated ? k / calRamp[(size_t) i] : k;   // at the signal's level, like the dry
            const auto slot = (start + (uint64_t) i) & (kScopeSize - 1);
            scope[slot].store ({ cl * g, ad * g }, std::memory_order_relaxed);
        }
        scopeEnd = start + (uint64_t) n;
    }

    // Blend: the dry tap of the path in use, or faded between two paths along with the wet
    {
        const int from = engine.lastFadeFrom(), to = engine.lastFadeTo(), now = engine.getCurrentPath();
        const float* w = engine.lastFadeWeights();
        for (int i = 0; i < n; ++i)
        {
            const float wv = wetVol.getNextValue(), dv = dryVol.getNextValue();
            for (int c = 0; c < numCh; ++c)
            {
                float d;
                if (from < 0) d = dryBuf.getSample (now * 2 + c, i);
                else
                {
                    const float a = dryBuf.getSample (from * 2 + c, i), b = dryBuf.getSample (to * 2 + c, i);
                    d = a + w[i] * (b - a);
                }
                float* y = buffer.getWritePointer (c);
                y[i] = y[i] * wv + d * dv;
            }
        }
    }

    for (int i = 0; i < n; ++i)
    {
        const float g = outGain.getNextValue();
        for (int c = 0; c < numCh; ++c) buffer.getWritePointer (c)[i] *= g;
    }

    // Loudness Match, output side: K-weighted power of the mix before the correction, both averaged
    // over ~3 s (per block); the correction moves linearly across the block
    {
        double pOut = 0.0;
        for (int c = 0; c < numCh; ++c)
        {
            const float* y = buffer.getReadPointer (c);
            for (int i = 0; i < n; ++i) { const double v = kOut[(size_t) c].process (y[i]); pOut += v * v; }
        }
        const double a = 1.0 - std::exp (-(double) n / (3.0 * getSampleRate()));
        loudIn  += a * (pIn / n - loudIn);
        loudOut += a * (pOut / n - loudOut);
        const double prev = loudGain;
        if (loudIn > 1.0e-8 && loudOut > 1.0e-12)   // hold while the input is near silence (about -80 LUFS)
            loudGain = juce::jlimit (0.25, 4.0, std::sqrt (loudIn / loudOut));
        loudAmount.setTargetValue (pLoud->load() > 0.5f ? 1.0f : 0.0f);
        if (loudAmount.isSmoothing() || loudAmount.getTargetValue() > 0.0f)
            for (int i = 0; i < n; ++i)
            {
                const double g = 1.0 + loudAmount.getNextValue() * (prev + (loudGain - prev) * (i + 1) / n - 1.0);
                for (int c = 0; c < numCh; ++c) buffer.getWritePointer (c)[i] *= (float) g;
            }
        else
            loudAmount.skip (n);
    }

    for (int c = 0; c < juce::jmin (2, numCh); ++c)
        outPeak[c].store (buffer.getMagnitude (c, 0, n));
    if (numCh == 1) { outPeak[1].store (outPeak[0].load()); inPeak[1].store (inPeak[0].load()); }
}

int LustreAudioProcessor::copyScope (float* clean, float* added, int n) const noexcept
{
    if (n <= 0 || n > kScopeSize) return 0;
    const auto start = scopeStart.load();
    const auto end = scopeEnd.load();
    const auto count = juce::jmin ((uint64_t) n, end - start);
    const auto first = end - count;
    const int pad = n - (int) count;
    std::fill_n (clean, pad, 0.0f);
    std::fill_n (added, pad, 0.0f);
    for (int i = pad; i < n; ++i)
    {
        const auto slot = (first + (uint64_t) (i - pad)) & (kScopeSize - 1);
        const auto sample = scope[slot].load (std::memory_order_relaxed);
        clean[i] = sample.clean;
        added[i] = sample.added;
    }
    return scopeStart.load() == start && scopeReserved.load() - first <= kScopeSize ? n : 0;
}

// Only the timer's own synchronous Output echo is ignored. Host automation on another
// thread still reaches parameterChanged while setValueNotifyingHost is on the stack.
struct OutputEcho
{
    LustreAudioProcessor* owner = nullptr;
    float value = 0;
};
static thread_local OutputEcho mirroringOutput;

void LustreAudioProcessor::parameterChanged (const juce::String& id, float value)
{
    const bool inputChanged = id == ParamIDs::input;
    if (! inputChanged && mirroringOutput.owner == this && std::abs (value - mirroringOutput.value) < 1.0e-4f)
        return;

    // Input and Output can be delivered on different threads. Rebase on any intervening
    // change. The audio callback itself only loads the published pair once.
    auto previous = trims.load();
    Trims next;
    do
    {
        if (restoring.load()) return;
        next = previous;
        if (inputChanged)
        {
            if (pAuto->load() > 0.5f)
                next.output = juce::jlimit (kOutMin, kOutMax, previous.output - (value - previous.input));
            next.input = value;
        }
        else
            next.output = value;
    }
    while (! trims.compare_exchange_strong (previous, next));
}

void LustreAudioProcessor::followInputTrim()
{
    if (restoring.load() || following) return;
    if (std::abs (trims.load().output - pOutput->load()) < 1.0e-4f) return;
    const juce::ScopedValueSetter<bool> guard (following, true);
    auto* out = apvts.getParameter (ParamIDs::output);
    out->beginChangeGesture();
    {
        const float target = trims.load().output;
        const juce::ScopedValueSetter<OutputEcho> mirror (mirroringOutput, OutputEcho { this, target });
        out->setValueNotifyingHost (out->convertTo0to1 (target));
    }
    out->endChangeGesture();
}

void LustreAudioProcessor::timerCallback()
{
    followInputTrim();
}

lustre::Voicing LustreAudioProcessor::currentVoicing() const
{
    const double r = pRed->load() / 30.0;
    const double b = pLink->load() > 0.5f ? r : pBlue->load() / 30.0;   // linked: Red's knob sets both
    auto v = lustre::cashmereVoicing (pRedOn->load() > 0.5f, pBlueOn->load() > 0.5f, r, b,
                                  pHarm->load() / 30.0, pZener->load() > 0.5f);
    v.depth = pDepth->load() > 0.5f;
    return v;
}

// State versions
//  (none) earlier builds: oversampling stored as {4x, 8x, 16x} or (briefly) {2x, 4x, 8x} under the
//         same format, so the two can't be told apart. Index + 1 (capped at 8x) is right for the
//         first and only ever raises the second (2x -> 4x, 4x -> 8x): no session loses oversampling.
//  2      oversampling 2x / 4x / 8x; Classic (Off/Red/Blue + Texture %) and Super (Cashmere In, Red,
//         Blue, Harmonics, Zener) behind a Mode switch.
//  3      one Cashmere section: Red On, Blue On, Red, Blue, Link, Harmonics, Zener.
static constexpr int kStateVersion = 5;
//  4      Low Latency (removed in 2.1.0), Channel Tolerance, Bias Memory, Loudness Match added. Older sessions get
//         Channel Tolerance off (their sound unchanged); the others default to off anyway.
//  5      Auto Gain links the trims instead of hiding a gain: the Output Trim now carries the make-up
//         (range -24..+12, was -12..+12). Older sessions with Auto Gain on get output - input, which
//         sounds the same. The Blend's dry signal is now taken after the Input Trim: unchanged with
//         Auto Gain on; with it off, Blend below 100 % and the Input Trim away from 0 the dry part
//         now follows the Input Trim.

// Maps a version < 3 state onto the Cashmere controls.
static void migrateToCashmere (juce::ValueTree& tree)
{
    auto get = [&] (const char* id, double dflt)
    {
        for (auto c : tree) if (c.getProperty ("id").toString() == id) return (double) c.getProperty ("value");
        return dflt;
    };
    auto set = [&] (const char* id, double v)
    {
        for (auto c : tree) if (c.getProperty ("id").toString() == id) { c.setProperty ("value", v, nullptr); return; }
        juce::ValueTree c ("PARAM"); c.setProperty ("id", id, nullptr); c.setProperty ("value", v, nullptr); tree.appendChild (c, nullptr);
    };
    // Two version 2 IDs carried a section name that is no longer used. They are the only ones there that
    // start with "classic" (the Off / Red / Blue choice) or end with "In" (the section's in/out button).
    for (auto c : tree)
    {
        const auto id = c.getProperty ("id").toString();
        if (id.startsWith ("classic")) c.setProperty ("id", "classicChoice", nullptr);
        else if (id.endsWith ("In"))   c.setProperty ("id", "sectionIn", nullptr);
    }
    const int mode = (int) std::lround (get ("mode", 1));
    if (mode == 0)   // Classic: Off / Red / Blue with Texture 0..100 % (= 0..30)
    {
        const int sel = (int) std::lround (get ("classicChoice", 1));
        const double amt = juce::jlimit (0.0, 30.0, std::round (get ("texture", 50) * 0.3));
        set (ParamIDs::redOn, sel == 1 ? 1 : 0);
        set (ParamIDs::blueOn, sel == 2 ? 1 : 0);
        set (ParamIDs::red, sel == 2 ? 15 : amt);
        set (ParamIDs::blue, sel == 2 ? amt : 15);
        set (ParamIDs::harmonics, 0);
        set (ParamIDs::zener, 0);   // Classic had no Zener
    }
    else             // Super: Cashmere In, Red, Blue, Harmonics, Zener keep their values
    {
        const bool in = get ("sectionIn", 1) > 0.5;
        const double r = get (ParamIDs::red, 15), b = get (ParamIDs::blue, 15);
        set (ParamIDs::redOn, in && (r > 0 || b <= 0) ? 1 : 0);
        set (ParamIDs::blueOn, in && b > 0 ? 1 : 0);
        set (ParamIDs::harmonics, get (ParamIDs::harmonics, 15));
    }
    set (ParamIDs::link, 0);
    for (auto id : { "mode", "classicChoice", "texture", "sectionIn" })
        for (int i = tree.getNumChildren(); --i >= 0;)
            if (tree.getChild (i).getProperty ("id").toString() == id) tree.removeChild (i, nullptr);
}

void LustreAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    const juce::ScopedLock lock (stateLock);
    auto state = apvts.copyState();
    state.setProperty ("stateVersion", kStateVersion, nullptr);
    // Preserve a pending knob update in v5 format, including saves inside a host callback.
    const auto levels = trims.load();
    auto input = state.getChildWithProperty ("id", ParamIDs::input);
    auto output = state.getChildWithProperty ("id", ParamIDs::output);
    input.setProperty ("value", levels.input, nullptr);
    float anchor = levels.input + (levels.output - (float) output.getProperty ("value"));
    state.removeProperty ("pendingOutput", nullptr);
    if (pAuto->load() < 0.5f || anchor < -12.0f || anchor > 24.0f)
    {
        // A link disabled before the timer ran, or a clamp reversal outside the v5
        // anchor range. Preserve the exact host parameters as well as the audible level.
        if (std::abs (levels.output - (float) output.getProperty ("value")) > 1.0e-4f)
            state.setProperty ("pendingOutput", levels.output, nullptr);
        anchor = levels.input;
    }
    state.setProperty ("linkedInput", anchor, nullptr);
    state.setProperty ("uiScale", uiScale.load(), nullptr);
    if (auto xml = state.createXml()) copyXmlToBinary (*xml, destData);
}

void LustreAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    restoreState (data, sizeInBytes);
}

bool LustreAudioProcessor::restoreState (const void* data, int sizeInBytes)
{
    // JUCE XML chunks have an eight-byte header. Reject truncated payloads
    // before JUCE can parse a shorter prefix as a complete document.
    if (data == nullptr || sizeInBytes <= 8
        || juce::ByteOrder::littleEndianInt (static_cast<const char*> (data) + 4) > (juce::uint32) (sizeInBytes - 8))
        return false;
    const juce::ScopedLock lock (stateLock);
    auto xml = getXmlFromBinary (data, sizeInBytes);
    if (! xml || ! xml->hasTagName (apvts.state.getType()) || ! xml->getChildByName ("PARAM"))
        return false;

    auto tree = juce::ValueTree::fromXml (*xml);
    const int version = (int) tree.getProperty ("stateVersion", 1);
    // Low Latency was removed in 2.1.0: drop it from older sessions before APVTS binds the IDs.
    for (int i = tree.getNumChildren(); --i >= 0;)
        if (tree.getChild (i).getProperty ("id").toString() == ParamIDs::lowLatency)
            tree.removeChild (i, nullptr);
    if (version < 2)
        for (auto child : tree)
            if (child.getProperty ("id").toString() == ParamIDs::oversample)
                child.setProperty ("value", juce::jmin (2, (int) std::lround ((double) child.getProperty ("value")) + 1), nullptr);
    if (version < 3) migrateToCashmere (tree);
    if (version < 4)
    {
        juce::ValueTree t ("PARAM");
        t.setProperty ("id", ParamIDs::tolerance, nullptr);
        t.setProperty ("value", 0.0f, nullptr);
        for (int i = tree.getNumChildren(); --i >= 0;)
            if (tree.getChild (i).getProperty ("id").toString() == ParamIDs::tolerance) tree.removeChild (i, nullptr);
        tree.appendChild (t, nullptr);
    }
    if (version < 5)
    {
        // the hidden Auto Gain compensation moves into the Output Trim
        auto get = [&] (const char* id, double dflt)
        {
            for (auto c : tree) if (c.getProperty ("id").toString() == id) return (double) c.getProperty ("value");
            return dflt;
        };
        if (get (ParamIDs::autoGain, 1) > 0.5)
        {
            const double o = juce::jlimit ((double) kOutMin, (double) kOutMax, get (ParamIDs::output, 0) - get (ParamIDs::input, 0));
            bool found = false;
            for (auto c : tree)
                if (c.getProperty ("id").toString() == ParamIDs::output) { c.setProperty ("value", o, nullptr); found = true; }
            if (! found)
            {
                juce::ValueTree t ("PARAM");
                t.setProperty ("id", ParamIDs::output, nullptr);
                t.setProperty ("value", o, nullptr);
                tree.appendChild (t, nullptr);
            }
        }
    }
    restoring = true;
    apvts.replaceState (tree);
    const float input = pInput->load();
    float output = pOutput->load();
    if (version >= 5 && tree.hasProperty ("pendingOutput"))
        output = juce::jlimit (kOutMin, kOutMax, (float) (double) tree.getProperty ("pendingOutput"));
    else if (version >= 5 && pAuto->load() > 0.5f && tree.hasProperty ("linkedInput"))
    {
        const float anchor = juce::jlimit (-12.0f, 24.0f, (float) (double) tree.getProperty ("linkedInput"));
        output = juce::jlimit (kOutMin, kOutMax, output - (input - anchor));
    }
    trims.store ({ input, output });
    restoring = false;
    if (tree.hasProperty ("uiScale"))
        uiScale = juce::jlimit (0.6f, 2.0f, (float) (double) tree.getProperty ("uiScale"));
    return true;
}

juce::AudioProcessorEditor* LustreAudioProcessor::createEditor() { return new LustreAudioProcessorEditor (*this); }

#ifndef LUSTRE_SNAPSHOT
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new LustreAudioProcessor(); }
#endif

#pragma once
#include <chrono>
#include <complex>

// A coherent 200 ms window after 200 ms settling, single channel at -12 dBFS.
// Time only engine.process(). Use as a relative cost estimate on the same machine.
inline int feedbackSweep()
{
    using Clock = std::chrono::steady_clock;
    juce::ScopedNoDenormals guard;
    constexpr int N = 9600, block = 240;
    std::puts ("mode,os,colour,amount,frequency,H2_dBc,H3_dBc,processing_ms");
    for (int os : {0,1,2})
    for (bool red : {false,true})
    for (int amount : {15,26,30})
    for (int mode : {0,1,2,3,4})
    {
        const int freq = red ? 3000 : 100;
        const double step = 2 * lustre::kPi * freq / 48000;
        const double a = amount / 30.0;
        auto v = lustre::cashmereVoicing (red, !red, a, a, 0, false);
        if (mode >= 3) v.transformerReturn = mode == 3 ? 0.30 : 0.60;
        if (mode == 0) { v.shaped = false; v.feedback = {}; }
        if (mode == 1) { v.shaped = false; v.feedback = {0.4-0.32*a,0.4-0.32*a}; }
        lustre::CashmereEngine engine;
        engine.limit20k = engine.adaa = true;
        engine.setVoicing (v);
        engine.prepare (48000, block, 1);
        engine.setOversamplingIndex (os, true);
        engine.reset();
        juce::AudioBuffer<float> samples (1, block);
        juce::dsp::AudioBlock<float> audio (samples);
        std::complex<double> h[4] {};
        double ms = 0;
        for (int pos = -N; pos < N; pos += block)
        {
            for (int i = 0; i < block; ++i)
                samples.setSample (0, i, float (0.251188643150958 * std::sin (step*(pos+i))));
            const auto start = Clock::now();
            engine.process (audio);
            ms += std::chrono::duration<double,std::milli> (Clock::now()-start).count();
            if (pos < 0) continue;
            for (int i = 0; i < block; ++i)
                for (int n = 1; n <= 3; ++n)
                    h[n] += double (samples.getSample (0,i)) * std::polar (1.0, -step*n*(pos+i));
        }
        if (engine.feedbackFailures() || !(std::abs (h[1]) > 1)) return 7;
        auto db = [&] (int n) { return 20 * std::log10 (std::abs (h[n]/h[1])); };
        if (!std::isfinite (db (2)) || !std::isfinite (db (3))) return 8;
        std::printf ("%s,%d,%s,%d,%d,%.3f,%.3f,%.3f\n", mode==4?"strong":mode==3?"coupled":mode==2?"shaped":mode==1?"scalar":"reference",
                     2<<os, red?"Red":"Blue", amount, freq, db(2), db(3), ms);
    }
    return 0;
}

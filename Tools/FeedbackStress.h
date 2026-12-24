#pragma once
#include <algorithm>
#include <cmath>
#include <cstdio>

// Offline integration test. Keep each factor request in place past the 30 ms
// warmup and 10 ms crossfade, while automating the voicing independently.
inline int feedbackStress (double strength = 0.0, bool dynamic = false)
{
    juce::ScopedNoDenormals guard;
    constexpr int lengths[] {1, 31, 257, 64, 7, 511, 103, 32};
    constexpr int factors[] {2, 0, 1, 2};
    constexpr int modes[] {3, 1, 2, 0, 3, 2, 1, 3};
    constexpr int maxBlock = 511;
    struct Test { int rate, latency; };
    for (const auto test : {Test{44100, 363}, Test{48000, 389}, Test{96000, 708}, Test{192000, 1342}})
    for (int channels : {1, 2})
    {
        const int rate = test.rate;
        const int latency = test.latency + (dynamic ? 70 * (rate / 1000) : 0);
        lustre::CashmereEngine engine;
        engine.broaderRed = dynamic;
        engine.protectSub = dynamic;
        const auto apply = [&] (lustre::Voicing v, double r, double b)
        {
            v.transformerReturn = strength;
            if (dynamic) v.programReturns = {lustre::nominalReturn (r), lustre::nominalReturn (b)};
            engine.setVoicing (v);
        };
        apply (lustre::cashmereVoicing (true, true, 1, 1, 1, false), 1, 1);
        engine.prepare (rate, maxBlock, channels);
        engine.setOversamplingIndex (2, true);
        engine.setAnalysis (true);
        juce::AudioBuffer<float> buffer (channels, maxBlock);
        int cursor = 0, blocks = 0;
        double peak = 0, tail = 0;
        const auto fail = [&] (const char* reason)
        {
            std::fprintf (stderr, "%s at %d Hz, %d ch, frame %d, peak %.6g, tail %.6g, "
                          "fallbacks %zu, recoveries %d\n", reason, rate, channels, cursor,
                          peak, tail, engine.feedbackFailures(), engine.getRecoveries());
            return 12;
        };

        // Eight 30 ms scenes. Follow with a long natural decay at 48 kHz,
        // then verify a hard reset clears all delay and feedback history.
        const int scene = rate * 3 / 100;
        const int decay = rate == 48000 ? rate * 6 / 5 : rate / 20;
        for (int j = 0; j <= 9; ++j)
        {
            if (j < 8)
            {
                if (j % 2 == 0) engine.setOversamplingIndex (factors[j/2]);
                const double red = j % 3 == 1 ? 0.0 : 1.0;
                const double blue = j % 3 == 0 ? 0.5 : 1.0;
                apply (lustre::cashmereVoicing ((modes[j]&1) != 0, (modes[j]&2) != 0,
                                   red, blue, j % 2 == 0 ? 0.0 : 1.0, j == 2 || j == 5), red, blue);
                engine.setChannelTolerance (channels == 2 && j % 2 != 0);
                engine.setBiasMemory (j >= 3);
            }
            if (j == 9) engine.reset();
            int remaining = j < 8 ? scene : j == 8 ? decay : latency + maxBlock;
            while (remaining > 0)
            {
                const int n = std::min (remaining, lengths[blocks++ % 8]);
                buffer.clear();
                if (j < 8)
                    for (int c = 0; c < channels; ++c)
                    for (int i = 0; i < n; ++i)
                    {
                        const double t = 2 * lustre::kPi * (cursor + i) / rate;
                        const double x = 0.45 * std::sin (73*t + c) + 0.17 * std::sin (400*t)
                                       + 0.2 * std::sin (2000*t - c) + 0.18 * std::sin (2050*t);
                        buffer.setSample (c, i, float ((j % 2 ? 4.0 : 0.25) * x));
                    }
                juce::dsp::AudioBlock<float> audio (buffer.getArrayOfWritePointers(),
                                                    size_t(channels), size_t(n));
                engine.process (audio);
                if (engine.getRecoveries() || engine.feedbackFailures()) return fail ("DSP recovery");
                if (engine.getLatency() != latency) return fail ("latency changed");
                for (int c = 0; c < channels; ++c)
                for (int i = 0; i < n; ++i)
                {
                    const double y = std::abs (double (buffer.getSample (c, i)));
                    if (!std::isfinite (y) || !std::isfinite (engine.getClean (c)[i])
                        || !std::isfinite (engine.getResidual (c)[i])) return fail ("non-finite signal");
                    peak = std::max (peak, y);
                    if (y > 32.0) return fail ("runaway amplitude");
                    if (j == 8 && remaining-i <= rate/100) tail = std::max (tail, y);
                    if (j == 9 && y > 1.e-7) return fail ("history survived reset");
                }
                cursor += n;
                remaining -= n;
            }
            if (j < 8 && j % 2 && engine.getCurrentPath() !=
                lustre::CashmereEngine::effectiveIndex (rate, factors[j/2])) return fail ("factor switch");
        }
        if (peak < 0.1) return fail ("unexpected silence");
        // Allow for the intentional hysteresis leak and the 2.5 Hz DC blocker.
        if (rate == 48000 && tail > 1.e-3) return fail ("sustained output after overload");
        std::printf ("stress %d Hz %d ch, peak %.6g, tail %.6g after %.2f s\n",
                     rate, channels, peak, tail, double (decay)/rate);
    }
    return 0;
}

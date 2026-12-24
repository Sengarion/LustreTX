// Deterministic interleaved stereo render for comparison against the pre-feedback build.
#include "../Source/Voicings.h"
#include <cstdio>
#include <fstream>
#include <string>
#include "FeedbackSweep.h"
#include "FeedbackStress.h"
#include "FeedbackListen.h"
#include "TransformerMix.h"

int main (int argc, char** argv)
{
    if (argc == 5 && std::string (argv[1]) == "dynamicMix") return transformerMix (argv[2], argv[3], 0.0, std::stoi (argv[4]) != 0, true);
    if (argc == 6 && std::string (argv[1]) == "mix") return transformerMix (argv[2], argv[3], std::stod (argv[4]), std::stoi (argv[5]) != 0);
    if (argc == 2 && std::string (argv[1]) == "transformerStress")
    {
        if (auto result = feedbackStress (0.30)) return result;
        return feedbackStress (0.60);
    }
    if (argc == 2 && std::string (argv[1]) == "dynamicStress") return feedbackStress (0.0, true);
    if (argc == 2 && std::string (argv[1]) == "stress") return feedbackStress();
    if (argc == 3 && std::string (argv[1]) == "driven") return feedbackListen (argv[2], true);
    if (argc == 3 && std::string (argv[1]) == "listen") return feedbackListen (argv[2]);
    if (argc == 2 && std::string (argv[1]) == "sweep") return feedbackSweep();
    if (argc == 4 && std::string (argv[1]) == "compare")
    {
        std::ifstream reference (argv[2], std::ios::binary), scalar (argv[3], std::ios::binary);
        for (int test = 0; test < 72; ++test)
        {
            double peak = 0;
            for (int i = 0; i < 32*256*2; ++i)
            {
                float a, b;
                if (!reference.read (reinterpret_cast<char*> (&a), sizeof a)
                    || !scalar.read (reinterpret_cast<char*> (&b), sizeof b)) return 9;
                peak = std::max (peak, std::abs (double (a)-b));
            }
            const bool off = (test / 6) % 4 == 0;
            if (off ? peak != 0 : peak < 1e-7)
            {
                std::fprintf (stderr, "Unexpected A/B difference in render %d: %g\n", test, peak);
                return 10;
            }
        }
        return reference.peek() == EOF && scalar.peek() == EOF ? 0 : 11;
    }
    if (argc != 3) return 2;
    const std::string mode = argv[1];
    if (mode != "reference" && mode != "scalar" && mode != "shaped") return 2;
    std::ofstream out (argv[2], std::ios::binary);
    juce::ScopedNoDenormals guard;
    constexpr int block = 256;
    for (int os : {0,1,2})
    for (int zone : {0,1,2,3})
    for (int amount : {15,26,30})
    for (bool zener : {false,true})
    {
        lustre::CashmereEngine e;
        e.limit20k = true;
        e.adaa = true;
        e.setBiasMemory (true);
        const double a = amount / 30.0;
        auto v = lustre::cashmereVoicing (zone & 1, zone & 2, a, a, zener ? 1.0 : 0.0, zener);
        if (mode == "reference") { v.feedback = {}; v.shaped = false; }
        else if (mode == "scalar")
        {
            v.shaped = false;
            v.feedback = { (zone & 1) ? 0.4 - 0.32*a : 0.0, (zone & 2) ? 0.4 - 0.32*a : 0.0 };
        }
        else if (zone && v.feedback[0] + v.feedback[1] == 0.0) return 6;
        e.setVoicing (v);
        e.prepare (48000, block, 2);
        e.setOversamplingIndex (os, true);
        e.reset();
        if (e.getLatency() != 389) return 3;
        juce::AudioBuffer<float> buffer (2, block);
        double peak = 0, sum = 0;
        constexpr int blocks = 32;
        for (int j = 0; j < blocks; ++j)
        {
            for (int c = 0; c < 2; ++c)
            for (int i = 0; i < block; ++i)
            {
                const double t = 2 * lustre::kPi * (j*block + i) / 48000;
                const double gain = j < 8 ? 0.15 : j < 20 ? 1.0 : j < 24 ? 3.0 : 0.0;
                buffer.setSample (c, i, float (gain * (0.42 * sin (100*t) + 0.13 * sin (400*t)
                    + 0.18 * sin (2000*t+c) + 0.16 * sin (2050*t) + 0.08 * sin (7013*t))));
            }
            juce::dsp::AudioBlock<float> audio (buffer);
            e.process (audio);
            for (int i = 0; i < block; ++i)
            for (int c = 0; c < 2; ++c)
            {
                const float x = buffer.getSample (c,i);
                if (!std::isfinite (x)) return 4;
                peak = std::max (peak, std::abs (double (x)));
                sum += double (x)*x;
                out.write (reinterpret_cast<const char*> (&x), sizeof x);
            }
        }
        if (e.feedbackFailures()) return 7;
        std::printf ("%dx zone=%d amount=%d drive=%d zener=%d latency=389 peak=%.9f rms=%.9f\n",
                     2<<os, zone, amount, zener?30:0, int(zener), peak, sqrt (sum/(2*block*blocks)));
    }
    out.close();
    return out ? 0 : 5;
}

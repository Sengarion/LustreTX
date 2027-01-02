// Checks the Depth switch (Source/RedDepth.h) on the engine itself. Non-zero exit if anything fails.
#include "../Source/CashmereEngine.h"
#include "../Source/Voicings.h"
#include <cstdio>
#include <vector>
#include <chrono>
using namespace eburklangtx;
using Mono = std::vector<float>;
using Stereo = std::array<Mono, 2>;
static int failures = 0;
static void check (bool ok, const char* what, double value, const char* unit)
{
    std::printf ("%-4s %-66s %10.3f %s\n", ok ? "ok" : "FAIL", what, value, unit);
    failures += ! ok;
}
static Voicing voice (double r, double b, bool depth)
{
    auto v = cashmereVoicing (r >= 0, b >= 0, std::max (0.0, r) / 30, std::max (0.0, b) / 30, 0.0, false);
    v.depth = depth;
    return v;
}
struct Rig
{
    CashmereEngine e;
    double fs; int pos = 0;
    Rig (const Voicing& v, double rate = 48000, int os = 1, int block = 480) : fs (rate)
    {
        e.setVoicing (v); e.prepare (fs, block, 2); e.setOversamplingIndex (os, true); e.reset();
    }
    void run (Stereo& s, int from, int n) { float* c[2] { s[0].data() + from, s[1].data() + from }; juce::dsp::AudioBlock<float> b (c, 2, (size_t) n); e.process (b); }
    void all (Stereo& s, int block = 480) { for (int p = 0, n = (int) s[0].size(); p < n; p += block) run (s, p, std::min (block, n - p)); }
};
static Stereo noise (double fs, double seconds, double peak, int seed = 3)   // pink-ish, half shared, 2 Hz level swing
{
    juce::Random r (seed); Stereo s; const int n = int (fs * seconds);
    double a = 0, b = 0, m = 0; for (auto& c : s) c.resize ((size_t) n);
    for (int i = 0; i < n; ++i)
    {
        const double w = r.nextFloat() * 2 - 1, x = r.nextFloat() * 2 - 1, y = r.nextFloat() * 2 - 1;
        m += 0.15 * (w - m); a += 0.3 * (x - a); b += 0.3 * (y - b);
        const double env = peak * (0.55 + 0.45 * std::cos (4 * kPi * i / fs));
        s[0][(size_t) i] = float (env * (m + 0.3 * a)); s[1][(size_t) i] = float (env * (m + 0.3 * b));
    }
    return s;
}
static double worst (const Stereo& a, const Stereo& b, int from = 0) { double m = 0; for (int c = 0; c < 2; ++c) for (size_t i = (size_t) from; i < a[0].size(); ++i) m = std::max (m, (double) std::abs (a[(size_t) c][i] - b[(size_t) c][i])); return 20 * std::log10 (m + 1e-12); }
static double tone (const Mono& y, double f, double fs, int from, int n) { std::complex<double> s; for (int i = 0; i < n; ++i) s += (double) y[(size_t) (from + i)] * (0.5 - 0.5 * std::cos (2 * kPi * i / n)) * std::polar (1.0, -2 * kPi * f * i / fs); return 4 * std::abs (s) / n; }

int main()
{
    {   // Red off: the switch must do nothing at all
        auto a = noise (48000, 2, 0.5), b = a; Rig (voice (-1, 15, false)).all (a); Rig (voice (-1, 15, true)).all (b);
        check (worst (a, b) <= -239, "Blue alone is identical with Depth on and off", worst (a, b), "dB");
    }
    {   // block size must not matter
        auto a = noise (48000, 2, 0.5), b = a; Rig (voice (15, 8, true)).all (a, 480); Rig (voice (15, 8, true)).all (b, 37);
        check (worst (a, b) < -110, "Blocks of 480 and 37 samples give the same sound", worst (a, b), "dBFS");
    }
    for (double fs : { 44100.0, 48000.0, 96000.0, 192000.0 })   // finite and no louder than expected at every rate, also overloaded
        for (double pk : { 0.5, 8.0 })
        {
            auto a = noise (fs, 1.0, pk), in = a; Rig (voice (30, 30, true), fs, 2).all (a); double m = 0, mi = 0; bool fin = true;
            for (int c = 0; c < 2; ++c) for (size_t i = 0; i < a[0].size(); ++i) { fin &= std::isfinite (a[(size_t) c][i]); m = std::max (m, (double) std::abs (a[(size_t) c][i])); mi = std::max (mi, (double) std::abs (in[(size_t) c][i])); }
            char t[90]; std::snprintf (t, 90, "%.1f kHz, input peak %.1f: finite, output peak re input", fs / 1000, mi);
            check (fin && m < 1.6 * mi && m > 0.2 * mi, t, 20 * std::log10 (m / mi), "dB");
        }
    {   // switching while a tone plays: no click
        auto make = [] { Stereo s; for (auto& c : s) { c.resize (96000); for (size_t i = 0; i < c.size(); ++i) c[i] = float (0.05 * std::sin (2 * kPi * 2000 * i / 48000)); } return s; };
        auto a = make(); Rig r (voice (25, -1, false)); int k = 0;
        for (int p = 0; p < 96000; p += 480) { if (p % 9600 == 0) r.e.setVoicing (voice (25, -1, ++k & 1)); r.run (a, p, 480); }
        auto b = make(), o = b; Rig (voice (25, -1, true)).all (b); Rig (voice (25, -1, false)).all (o);
        // Notch out the tone and its harmonics; what is left is a click. Reference: a hard splice of the two sounds.
        auto click = [] (Mono y) { std::vector<double> x (y.begin(), y.end()); for (int k = 1; k <= 11; ++k) { const double c = 2 * std::cos (2 * kPi * 2000 * k / 48000), g = 1 / (2 + std::abs (c)); for (size_t i = x.size(); i-- > 2;) x[i] = g * (x[i] - c * x[i-1] + x[i-2]); }
            double m = 0; for (size_t i = 20000; i < x.size(); ++i) m = std::max (m, std::abs (x[i])); return 20 * std::log10 (m + 1e-15); };
        Mono splice = o[0]; std::copy (b[0].begin() + 60007, b[0].end(), splice.begin() + 60007);
        std::printf ("     steady: on %.1f, off %.1f; hard splice %.1f dBFS\n", click (b[0]), click (o[0]), click (splice));
        const double q = click (a[0]);
        check (q < click (splice) - 20 && q < -110, "Click left when switching Depth on and off while playing", q, "dBFS");
    }
    {   // Steady Red: a 3 kHz tone 18 dB below a loud one keeps more of its H2 than without
        double h[2][2]; int j = 0;
        for (bool on : { false, true }) { int i = 0; for (double db : { -18.0, -36.0 }) { Stereo s; for (auto& c : s) { c.resize (144000); for (size_t n = 0; n < c.size(); ++n) c[n] = float (std::pow (10, db / 20) * std::sin (2 * kPi * 3000 * n / 48000)); }
            Rig (voice (15, -1, on)).all (s); h[j][i++] = 20 * std::log10 (tone (s[0], 6000, 48000, 96000, 48000) / tone (s[0], 3000, 48000, 96000, 48000)); } ++j; }
        check (h[0][0] - h[0][1] > 14 && h[1][0] - h[1][1] < 11.5, "18 dB quieter 3 kHz: H2 falls (without / with Depth: next line)", h[1][0] - h[1][1], "dB");
        std::printf ("     without Depth it falls %.1f dB; H2 at -18 dBFS: %.1f without, %.1f with\n", h[0][0] - h[0][1], h[0][0], h[1][0]);
    }
    {   // Air's 2nd harmonic rises with frequency, and is absent in the lows
        double add[3]; int i = 0;
        for (double f : { 100.0, 1000.0, 4000.0 }) { double y[2]; int j = 0; for (bool on : { false, true }) { Stereo s; for (auto& c : s) { c.resize (144000); for (size_t n = 0; n < c.size(); ++n) c[n] = float (0.25 * std::sin (2 * kPi * f * n / 48000)); }
            auto v = voice (15, -1, true); if (! on) v.airSeconds = 0; Rig (v).all (s); y[j++] = tone (s[0], 2 * f, 48000, 96000, 48000) / 0.25; } add[i++] = 20 * std::log10 (std::abs (y[1] - y[0]) + 1e-9); }
        check (add[0] < -100, "Air at 100 Hz: change of the 2nd harmonic", add[0], "dB re tone");
        check (add[2] > add[1] + 6, "Air at 4 kHz is stronger than at 1 kHz by", add[2] - add[1], "dB");
    }
    {   // stereo: one shared gain, no net delay. Identical channels stay identical (tolerance off)
        auto a = noise (48000, 2, 0.5); a[1] = a[0]; Rig (voice (20, 10, true)).all (a); double d = 0; for (size_t i = 0; i < a[0].size(); ++i) d = std::max (d, (double) std::abs (a[0][i] - a[1][i]));
        check (d == 0, "A centred source stays exactly centred", d, "");
    }
    {   // oversampling switch while playing: both settle to about the same sound
        auto a = noise (48000, 4, 0.5), b = a; Rig r (voice (20, 10, true)); for (int p = 0; p < (int) a[0].size(); p += 480) { if (p == 48000) r.e.setOversamplingIndex (2); r.run (a, p, std::min (480, (int) a[0].size() - p)); }
        Rig (voice (20, 10, true), 48000, 2).all (b); check (worst (a, b, 144000) < -70, "After switching 4x to 8x: difference from 8x all along", worst (a, b, 144000), "dBFS");
    }
    {   // silence stays silent, and latency is unchanged
        Stereo s; for (auto& c : s) c.assign (96000, 0.0f); Rig r (voice (30, 30, true)); r.all (s); double m = 0; for (float v : s[0]) m = std::max (m, (double) std::abs (v));
        check (m < 1e-9, "Silence stays silent", m, ""); check (r.e.getLatency() == Rig (voice (30, 30, false)).e.getLatency(), "Latency unchanged", r.e.getLatency(), "samples");
    }
    {   // without and with Depth in turns, best of 7 each: otherwise a busy moment of the machine can hit only one of them
        double t[2] = { 1e9, 1e9 };
        for (int k = 0; k < 7; ++k) for (int on : { 0, 1 }) { auto a = noise (48000, 3, 0.5); Rig r (voice (15, -1, on == 1)); const auto t0 = std::chrono::steady_clock::now(); r.all (a); t[on] = std::min (t[on], std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count() / 3 * 100); }
        check (t[1] < 1.35 * t[0], "CPU with Depth, Red alone, 4x (one core)", t[1], "%"); std::printf ("     without Depth %.3f %%\n", t[0]); }
    std::printf (failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures != 0;
}

// Measurement harness for Lustre TX.
//   LustreMeasure                 -> aliasing + harmonic summary at a few settings
#include "../Source/CashmereEngine.h"
#include "../Source/Voicings.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <algorithm>
#include <stdexcept>
#include <cstdio>
#include <complex>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>
#include <atomic>
#include <thread>
#include <cstring>

using namespace lustre;
static constexpr double FS = 48000.0;

static bool gLimit = true, gAdaa = true, gMem = false;
static std::vector<float> runSine (const Voicing& v, int osIdx, double freq, double dbfs, double seconds,
                                   double driveDb = 0.0)
{
    CashmereEngine eng;
    eng.limit20k = gLimit;
    eng.adaa = gAdaa;
    const int block = 480;
    eng.setVoicing (v);
    eng.prepare (FS, block, 1);
    eng.setBiasMemory (gMem);
    eng.setOversamplingIndex (osIdx, true);
    eng.setApplyVoicingGain (true);
    eng.reset();
    const int total = (int) (FS * seconds);
    std::vector<float> out ((size_t) total);
    const double a = std::pow (10.0, (dbfs + driveDb) / 20.0), comp = std::pow (10.0, -driveDb / 20.0);
    std::vector<float> buf ((size_t) block);
    // Flush the added FIR latency before sampling the existing measurement window.
    const int skip = eng.protectSub ? int (eng.getLatency()) : 0;
    for (int pos = 0; pos < total + skip; pos += block)
    {
        const int n = std::min (block, total + skip - pos);
        for (int i = 0; i < n; ++i)
        {
            const int k = pos + i;
            buf[(size_t) i] = (float) ((k < 96 ? k / 96.0 : 1.0) * a * std::sin (2.0 * kPi * freq * k / FS));
        }
        float* chans[1] = { buf.data() };
        juce::dsp::AudioBlock<float> b (chans, 1, (size_t) n);
        eng.process (b);
        for (int i = std::max (0, skip-pos); i < n; ++i) out[(size_t) (pos + i - skip)] = (float) (buf[(size_t) i] * comp);
    }
    return out;
}

static double ampAt (const std::vector<float>& x, size_t start, size_t len, double f)
{
    std::complex<double> acc = 0; double ws = 0;
    for (size_t i = 0; i < len; ++i)
    {
        const double t = (double) i / (double) (len - 1);
        const double w = 0.35875 - 0.48829 * std::cos (2 * kPi * t) + 0.14128 * std::cos (4 * kPi * t) - 0.01168 * std::cos (6 * kPi * t);
        acc += w * (double) x[start + i] * std::polar (1.0, -2 * kPi * f * (double) i / FS);
        ws += w;
    }
    return 2.0 * std::abs (acc) / ws;
}
static double db (double v) { return 20.0 * std::log10 (std::max (v, 1e-12)); }

struct Res { double gain; double h[6]; double thd; };
// rectangular DFT; exact (no leakage) when len holds a whole number of cycles of f
static double ampRect (const std::vector<float>& x, size_t start, size_t len, double f)
{
    std::complex<double> acc = 0, ph = 1.0;
    const std::complex<double> st = std::polar (1.0, -2 * kPi * f / FS);
    for (size_t i = 0; i < len; ++i) { acc += (double) x[start + i] * ph; ph *= st; }
    return 2.0 * std::abs (acc) / (double) len;
}

static Res measure (const Voicing& v, double f0, double lvl, double driveDb = 0.0, int os = 2)
{
    // the tone is moved onto the nearest 4 Hz bin so the 0.25 s window holds whole cycles
    const double f = std::max (4.0, std::round (f0 / 4.0) * 4.0);
    auto y = runSine (v, os, f, lvl, 0.5, driveDb);
    const size_t st = 9600, len = 12000;
    Res r; const double h1 = ampRect (y, st, len, f);
    r.gain = db (h1) - lvl; double s = 0;
    for (int k = 2; k <= 7; ++k)
    {
        r.h[k - 2] = k * f0 < 20000 ? db (ampRect (y, st, len, f * k) / h1) : 999;
        if (r.h[k - 2] < 900) s += std::pow (10.0, r.h[k - 2] / 10.0);
    }
    r.thd = 100.0 * std::sqrt (s);
    return r;
}

static void aliasReport (const char* name, const Voicing& v, int os, double f, double dbfs)
{
    auto y = runSine (v, os, f, dbfs, 1.5);
    const size_t st = 24000, N = 32768;
    const double h1 = ampAt (y, st, N, f);
    double worst = 0, wf = 0;
    for (double fr = 20; fr < 20000; fr += 7.0)
    {
        bool harm = false;
        for (int k = 1; k * f < 24000; ++k) if (std::abs (fr - k * f) < 60) harm = true;
        if (harm) continue;
        const double a = ampAt (y, st, N, fr);
        if (a > worst) { worst = a; wf = fr; }
    }
    std::printf ("  %-34s OS %2dx: worst non-harmonic spur %7.1f dBc at %6.0f Hz\n", name, 1 << (os + 1), db (worst / h1), wf);
}

// largest component between 20 kHz and 23.9 kHz, relative to the fundamental
static void bandReport (const char* name, const Voicing& v, int os, double f, double lvl)
{
    for (bool lim : { false, true })
    {
        gLimit = lim;
        auto y = runSine (v, os, f, lvl, 1.5);
        const size_t st = 24000, N = 32768;
        const double h1 = ampAt (y, st, N, f);
        double worst = 0, wf = 0;
        for (double fr = 20000; fr < 23900; fr += 3.0)
        {
            const double a = ampAt (y, st, N, fr);
            if (a > worst) { worst = a; wf = fr; }
        }
        double pk = 0; for (size_t i = st; i < y.size(); ++i) pk = std::max (pk, (double) std::abs (y[i]));
        const Res r = measure (v, f, lvl, 0.0, os);
        std::printf ("  %-30s %5.0f Hz OS %2dx  limit %-3s: worst 20-24 kHz %7.1f dBc at %6.0f Hz | peak %+5.2f dBFS | H2 %6.1f H3 %6.1f\n",
                     name, f, 1 << (os + 1), lim ? "on" : "off", db (worst / h1), wf, db (pk), r.h[0], r.h[1]);
    }
    gLimit = true;
}

// ADAA (2x / 4x): aliasing with and without it, and how far each factor's harmonics are from 8x
static int adaaReport()
{
    struct C { const char* n; Voicing v; };
    const C cases[] {
        { "Red 15", cashmereVoicing (true, false, 0.5, 0, 0, false) },
        { "Blue 30", cashmereVoicing (false, true, 0, 1, 0, false) },
        { "Both 30/30 + H30 + Zener", cashmereVoicing (true, true, 1, 1, 1, true) },
    };
    std::printf ("== Worst non-harmonic spur (dBc), 0 dBFS sines ==\n");
    for (auto& c : cases)
        for (double f : { 9973.0, 5011.0, 2003.0 })
        {
            std::printf ("%-26s %5.0f Hz:", c.n, f);
            for (int os = 0; os < 3; ++os)
                for (bool a : { false, true })
                {
                    if (os == 2 && a) continue;
                    gAdaa = a;
                    auto y = runSine (c.v, os, f, 0.0, 1.5);
                    const size_t st = 24000, N = 32768;
                    const double h1 = ampAt (y, st, N, f);
                    double worst = 0;
                    for (double fr = 20; fr < 20000; fr += 7.0)
                    {
                        bool harm = false;
                        for (int k = 1; k * f < 24000; ++k) if (std::abs (fr - k * f) < 60) harm = true;
                        if (! harm) worst = std::max (worst, ampAt (y, st, N, fr));
                    }
                    std::printf ("  %dx%s %6.1f", 1 << (os + 1), os == 2 ? "     " : (a ? "+ADAA" : "     "), db (worst / h1));
                }
            std::printf ("\n");
        }
    std::printf ("\n== Difference from 8x: gain / H2 / H3 / THD (dB), 0 and -12 dBFS ==\n");
    for (auto& c : cases)
        for (double l : { 0.0, -12.0 })
            for (double f : { 1000.0, 5000.0, 10000.0 })
            {
                gAdaa = false; const Res ref = measure (c.v, f, l, 0.0, 2);
                std::printf ("%-26s %+4.0f dBFS %5.0f Hz:", c.n, l, f);
                for (int os = 0; os < 2; ++os)
                    for (bool a : { false, true })
                    {
                        gAdaa = a; const Res r = measure (c.v, f, l, 0.0, os);
                        auto d = [] (double x, double y) { return (x > 900 || y > 900) ? 0.0 : x - y; };
                        std::printf ("  %dx%s %+5.2f %+5.1f %+5.1f %+5.1f", 1 << (os + 1), a ? "+A" : "  ", r.gain - ref.gain,
                                     d (r.h[0], ref.h[0]), d (r.h[1], ref.h[1]), 20 * std::log10 (r.thd / ref.thd));
                    }
                std::printf ("\n");
            }
    gAdaa = true;
    return 0;
}

// Bias memory: steady H2 at 101 Hz against level, off / on; then H2 of a -30 dBFS 101 Hz tone in
// 100 ms windows after 1 s at -6 dBFS.
static int memReport()
{
    struct C { const char* n; Voicing v; };
    const C cases[] {
        { "Red 15", cashmereVoicing (true, false, 0.5, 0, 0, false) },
        { "Red 30", cashmereVoicing (true, false, 1, 0, 0, false) },
        { "Blue 15", cashmereVoicing (false, true, 0, 0.5, 0, false) },
        { "Both 15/15", cashmereVoicing (true, true, 0.5, 0.5, 0, false) },
    };
    const double f = 101.0;
    std::printf ("== Steady H2 at 101 Hz (dB re fundamental), memory off / on ==\n%-12s", "");
    for (double l : { -36.0, -30.0, -24.0, -18.0, -12.0, -6.0, 0.0 }) std::printf ("   %+4.0f dBFS  ", l);
    std::printf ("\n");
    for (auto& c : cases)
    {
        std::printf ("%-12s", c.n);
        for (double l : { -36.0, -30.0, -24.0, -18.0, -12.0, -6.0, 0.0 })
        {
            gMem = false; const double off = measure (c.v, f, l, 0.0, 2).h[0];
            gMem = true;  auto y = runSine (c.v, 2, 100.0, l, 3.0);   // 3 s so the memory settles; 100 Hz = whole cycles
            const size_t st = (size_t) (2.5 * FS), len = 24000;
            const double on = db (ampRect (y, st, len, 200.0) / ampRect (y, st, len, 100.0));
            std::printf ("  %6.1f/%6.1f", off, on);
        }
        std::printf ("\n");
    }
    std::printf ("\n== H2 of -30 dBFS 100 Hz after 1 s at -6 dBFS, 100 ms windows from the drop ==\n");
    for (auto& c : cases)
        for (bool mem : { false, true })
        {
            CashmereEngine eng; eng.setVoicing (c.v); eng.prepare (FS, 480, 1); eng.setBiasMemory (mem);
            eng.setOversamplingIndex (2, true); eng.setApplyVoicingGain (true); eng.reset();
            const int total = (int) (3.0 * FS), drop = (int) (1.0 * FS);
            std::vector<float> out ((size_t) total), buf (480);
            for (int pos = 0; pos < total; pos += 480)
            {
                for (int i = 0; i < 480; ++i)
                {
                    const int k = pos + i;
                    const double a = std::pow (10.0, (k < drop ? -6.0 : -30.0) / 20.0);
                    buf[(size_t) i] = (float) (a * std::sin (2 * kPi * 100.0 * k / FS));
                }
                float* chans[1] = { buf.data() };
                juce::dsp::AudioBlock<float> b (chans, 1, 480);
                eng.process (b);
                std::copy (buf.begin(), buf.end(), out.begin() + pos);
            }
            std::printf ("%-12s mem %-3s:", c.n, mem ? "on" : "off");
            for (int w = 0; w < 20; w += 2)
            {
                const size_t st = (size_t) (drop + w * 4800);
                std::printf (" %6.1f", db (ampRect (out, st, 4800, 200.0) / ampRect (out, st, 4800, 100.0)));
            }
            std::printf ("   (0.0, 0.2, ... 1.8 s)\n");
        }
    gMem = false;
    return 0;
}

// Input selectivity and generated products are distinct specifications.
static int checkSubsonics()
{
    bool ok = true;
    for (int rate : {44100, 48000, 96000, 192000})
    {
        SubsonicGuard g;
        const int delay = g.prepare (rate);
        for (double f : {0., 5., 15., 20., 24., 25., 30., 35., 40., 50., 80., 1000.})
        {
            g.reset();
            double power = 0, ref = 0;
            for (int i = 0; i < 2*rate; ++i)
            {
                float wet = float (std::cos (2*kPi*f*i/rate)), clean = 0, r = 0;
                g.process (wet, clean, r);
                if (i < rate) continue;
                const double x = std::cos (2*kPi*f*(i-delay)/rate);
                power += r*r;
                ref += x*x;
                // Bound combined phase and magnitude error relative to a pure delay.
                if (f >= 80) ok &= std::abs (r-x) < 0.01;
                else if (f >= 50) ok &= std::abs (r-x) < 0.05;
                else if (f >= 40) ok &= std::abs (r-x) < 0.24;
            }
            const double level = db (std::sqrt (power/ref));
            if (f <= 25) ok &= level < -90;
            std::printf ("%d Hz rate, %g Hz residual %.4f dB\n", rate, f, level);
        }
        g.reset();
        for (int i = 0; i < 2*delay+1; ++i)
        {
            float wet = i == 0 ? 1.f : 0.f, clean = wet, r = 0;
            g.process (wet, clean, r);
            ok &= wet == (i == delay ? 1.f : 0.f) && r == 0.f;
        }
    }
    return ok ? 0 : 1;
}

static int inputZones()
{
    bool pass = true;
    for (double rate : { 44100., 48000., 96000., 192000. })
        for (bool red : { false, true })
        {
            ColourInput fir;
            fir.design (rate, red);
            auto response = [&] (double f)
            {
                double h = 0;
                for (size_t i = 0; i < fir.taps.size(); ++i)
                    h += fir.taps[i] * std::cos (2*kPi*f*((double) i - fir.radius (rate))/rate);
                return db (std::abs (h));
            };
            double stop = -240;
            for (double f = red ? 0 : 1000; f <= (red ? (kBroaderRed ? 25 : 600) : 20000); f += 5)
                stop = std::max (stop, response (f));
            std::printf ("%.0f %s stop max %.1f dB | 100 500 800 1k 2k 6k 10k 16k:", rate, red ? "Red" : "Blue", stop);
            for (double f : {100.,500.,800.,1000.,2000.,6000.,10000.,16000.}) std::printf (" %.1f", response (f));
            std::puts ("");
            if (red && kBroaderRed)
            {
                pass &= response (0) < -110 && response (25) < -38
                     && std::abs (response (50) + 28.7) < 0.5
                     && std::abs (response (100) + 18) < 0.7
                     && std::abs (response (200) + 12) < 0.3
                     && std::abs (response (400) + 8) < 0.2
                     && std::abs (response (600) + 5) < 0.2
                     && std::abs (response (1000) + 2) < 0.2
                     && std::abs (response (2000)) < 0.1
                     && std::abs (response (6000)) < 0.1
                     && std::abs (response (10000) + 6) < 0.2
                     && std::abs (response (16000) + 12) < 0.2;
                continue;
            }
            pass &= stop <= -60 && std::abs (response (800) + 20) < 2;
            if (red && kSmoothRed)
                pass &= std::abs (response (1000) + 6) < 1 && std::abs (response (2000)) < 0.2
                     && std::abs (response (4000) + 4.8) < 0.3 && std::abs (response (6000) + 20) < 0.5
                     && std::abs (response (10000) + 20) < 0.2 && std::abs (response (16000) + 20) < 0.2;
            else if (red) pass &= std::abs (response (1000) + 6) < 1 && std::abs (response (4000)) < 0.2
                           && std::abs (response (10000) + 6) < 1 && std::abs (response (16000) + 12) < 1;
            else pass &= std::abs (response (500) + 3) < 1 && std::abs (response (100)) < 0.2;
        }
    const auto red = cashmereVoicing (true, false, 1, 0, 0, false);
    const auto blue = cashmereVoicing (false, true, 0, 1, 0, false);
    const auto both = cashmereVoicing (true, true, 1, 1, 0, false);
    for (int os = 0; os < 3; ++os)
    {
        const auto b = measure (blue, 400, -6, 0, os);
        const auto h = measure (blue, 1200, -6, 0, os);
        const auto l = measure (red, 400, -6, 0, os);
        const auto combo = measure (both, 400, -6, 0, os);
        std::printf ("%dx Blue 400 Hz H3 %.1f dBc (Both %.1f), Blue 1200 Hz THD %.1f dB, Red 400 Hz THD %.1f dB\n",
                     2 << os, b.h[1], combo.h[1], db (h.thd / 100), db (l.thd / 100));
        pass &= b.h[1] > -100 && h.thd < 0.001;
        if (kBroaderRed)
            pass &= l.thd > 0.001 && l.thd < 20 && combo.h[1] > -100;
        else
            pass &= std::abs (combo.h[1] - b.h[1]) < 2 && l.thd < 0.001;
        for (double f : { 1000., 4000., 10000. })
        {
            const double change = measure (red, f, 0, 0, os).gain - measure (red, f, -40, 0, os).gain;
            std::printf ("  Red %.0f Hz 0 vs -40 dBFS gain change %.3f dB\n", f, change);
            pass &= change < 0.05;
        }
        // Check the oversampled correction independently of the two input FIRs.
        for (double rate : { 44100., 48000., 96000., 192000. })
        {
            const int factor = 2 << CashmereEngine::effectiveIndex (rate, os);
            const int d = RedResidualFilter::delay (rate) * factor;
            RedResidualFilter hp;
            hp.prepare (rate, factor, true);
            for (int i = 0; i <= 2*d; ++i)
                pass &= std::abs (hp.process (i == 0 ? 1.0 : 0.0) - (i == d ? 1.0 : 0.0)) < 1.e-12;
            hp.prepare (rate, factor);
            std::vector<double> ir ((size_t) (2*d + 1));
            for (int i = 0; i <= 2*d; ++i) ir[(size_t) i] = hp.process (i == 0 ? 1.0 : 0.0);
            for (int i = 0; i < d; ++i)
                pass &= std::abs (ir[(size_t) i] - ir[(size_t) (2*d-i)]) < 1e-12;
            auto response = [&] (double f)
            {
                double h = 0;
                for (int i = 0; i <= 2*d; ++i)
                    h += ir[(size_t) i] * std::cos (2*kPi*f*(i-d)/(rate*factor));
                return db (std::abs (h));
            };
            pass &= response (0) < -140 && response (50) < -78 && response (100) < -54
                 && response (200) < -31 && response (400) < -11 && response (650) < -8
                 && std::abs (response (1000) + 3) < 0.5 && response (2000) > -0.05;
            if (rate == FS)
            {
                std::printf ("  Red added signal dB at 50/100/200/400/500/650/800/1k/2k Hz:");
                for (double f : {50.,100.,200.,400.,500.,650.,800.,1000.,2000.})
                    std::printf (" %.2f", response (f));
                std::puts ("");
            }
        }
        for (bool paired : {false, true})
        for (int beat : {20, 50, 200})
        {
            CashmereEngine e;
            e.setVoicing (paired ? both : red); e.prepare (FS, 480, 1); e.setOversamplingIndex (os, true);
            e.setAnalysis (true); e.reset();
            std::vector<float> diff (48000);
            for (int pos = 0; pos < 96000; pos += 480)
            {
                float x[480];
                for (int i = 0; i < 480; ++i)
                {
                    const double t = 2*kPi*(pos+i)/FS;
                    x[i] = (float) (0.25 * (std::sin (2000*t) + std::sin ((2000+beat)*t)));
                }
                float* channel = x;
                juce::dsp::AudioBlock<float> block (&channel, 1, 480);
                e.process (block);
                if (pos >= 48000) std::copy_n (e.getResidual (0), 480, diff.data() + pos - 48000);
            }
            const double product = db (ampRect (diff, 0, diff.size(), beat));
            std::printf ("  %s 2000 + %d Hz generated %d Hz %.1f dBFS\n", paired ? "Both" : "Red", 2000+beat, beat, product);
            if (e.protectSub)
                pass &= beat < 25 ? product < -123 : product > -85 && product < -10;
            else if (beat == 50) pass &= product < -123;
        }
    }
    std::puts (pass ? "PASS" : "FAIL");
    return pass ? 0 : 1;
}

int main (int argc, char** argv)
{
    juce::ScopedNoDenormals nd;
    if (argc > 1 && std::string (argv[1]) == "subsonics") return checkSubsonics();
    if (argc > 1 && std::string (argv[1]) == "zones") return inputZones();
    if (argc > 1 && std::string (argv[1]) == "harmonics")
    {
        // what the Harmonics part of DRIVE adds to the Cashmere: THD (dB) at 15 / 22 / 30, per level, re DRIVE 0 (Zener off)
        struct S { const char* n; bool r, b; double rv, bv; };
        const S set[] { { "Red 15", true, false, 0.5, 0 }, { "Red 30", true, false, 1, 0 }, { "Blue 15", false, true, 0, 0.5 },
                        { "Both 15/15", true, true, 0.5, 0.5 }, { "Both 30/30", true, true, 1, 1 } };
        std::printf ("THD change re Harmonics 0 (dB), at 100 Hz | 1 kHz, levels -18 / -6 / 0 / +6 dBFS\n");
        for (auto& c : set)
            for (double h : { 15.0, 22.0, 30.0 })
            {
                std::printf ("%-11s H%2.0f ", c.n, h);
                for (double f : { 100.0, 1000.0 })
                {
                    for (double L : { -18.0, -6.0, 0.0, 6.0 })
                    {
                        const double t0 = measure (cashmereVoicing (c.r, c.b, c.rv, c.bv, 0, false), f, L).thd;
                        const double t1 = measure (cashmereVoicing (c.r, c.b, c.rv, c.bv, h / 30.0, false), f, L).thd;
                        std::printf (" %+5.1f", 20 * std::log10 (t1 / t0));
                    }
                    std::printf ("  |");
                }
                std::printf ("\n");
            }
        return 0;
    }
    if (argc > 1 && std::string (argv[1]) == "music")
    {
        // music [field=v | field+=v | field*=v ...] (env LUSTRE_DRIVE = DRIVE 0..30): a music-like signal (bass-heavy pink noise, peaks about
        // -6 dBFS) through each setting with the drawer's analysis on, 4x; prints what the saturation adds
        // (the residual) per octave band, in dB re full scale and re the clean signal in the same band.
        // Single tones can't show this: with many partials at once, intermodulation lands in every band.
        // Overrides change every non-off voicing (field names as in Voicing; for diagnosis).
        static const char* names[] { "tiltH", "tiltHf", "tiltL", "tiltLf", "emphH", "emphL", "drive", "knee", "bias", "biasEnv",
                                     "core", "zener", "zenerThr", "even", "evenSat", "evenFc", "hyst", "hystW", "hystFc", "gainDb" };
        auto apply = [&] (Voicing v)
        {
            for (int a = 2; a < argc; ++a)
            {
                std::string t = argv[a]; char op = '=';
                auto eq = t.find ('='); if (eq == std::string::npos) continue;
                std::string key = t.substr (0, eq); const double val = std::atof (t.c_str() + eq + 1);
                if (! key.empty() && (key.back() == '+' || key.back() == '*')) { op = key.back(); key.pop_back(); }
                for (int i = 0; i < Voicing::kNum; ++i)
                    if (key == names[i]) v[i] = op == '+' ? v[i] + val : op == '*' ? v[i] * val : val;
            }
            return v;
        };
        // the signal: white noise through a pink filter, a bass shelf and a top roll-off, 20 s
        const int total = (int) (FS * 20.0);
        std::vector<float> in ((size_t) total);
        {
            juce::Random rnd (7);
            double b0 = 0, b1 = 0, b2 = 0, lp = 0;
            Biquad bass; bass.setShelf (FS, 120.0, 8.0, false);
            Biquad top; top.setShelf (FS, 6000.0, -8.0, true);
            for (auto& x : in)
            {
                const double w = rnd.nextFloat() * 2.0 - 1.0;
                b0 = 0.99765 * b0 + w * 0.0990460; b1 = 0.96300 * b1 + w * 0.2965164; b2 = 0.57000 * b2 + w * 1.0526913;
                const double pink = b0 + b1 + b2 + w * 0.1848;
                lp += 0.5 * (pink - lp);
                x = (float) top.process (bass.process (pink));
            }
            double pk = 0; for (auto x : in) pk = std::max (pk, (double) std::abs (x));
            const double g = std::pow (10.0, -6.0 / 20.0) / pk; for (auto& x : in) x = (float) (x * g);
        }
        struct C { const char* n; bool r, b; double rv, bv; };
        const C set[] { { "Cashmere off", false, false, 0, 0 }, { "Red 4", true, false, 4 / 30.0, 0 }, { "Red 8", true, false, 8 / 30.0, 0 }, { "Red 15", true, false, 0.5, 0 }, { "Red 25", true, false, 25 / 30.0, 0 },
                        { "Red 30", true, false, 1, 0 }, { "Blue 15", false, true, 0, 0.5 }, { "Blue 30", false, true, 0, 1 },
                        { "Both 25/25", true, true, 25 / 30.0, 25 / 30.0 } };
        // "music zones" reports absolute RMS levels around the two transition regions.
        const bool zones = argc > 2 && std::string (argv[2]) == "zones";
        const std::vector<double> edges = zones
            ? std::vector<double> { 20, 60, 160, 300, 450, 550, 600, 700, 800, 900, 1000, 1200, 2000, 4000, 6000, 10000, 16000, 20000 }
            : std::vector<double> { 20, 40, 80, 160, 320, 640, 1280, 2560, 5120, 10240, 20000 };
        const int count = (int) edges.size() - 1;
        constexpr int order = 14, N = 1 << order;
        juce::dsp::FFT fft (order);
        auto bandsOf = [&] (const std::vector<float>& x, std::vector<double>& out)
        {
            out.assign ((size_t) count, 0.0);
            std::vector<float> w ((size_t) N * 2);
            int frames = 0;
            for (size_t st = (size_t) FS * 2; st + N <= x.size(); st += N / 2, ++frames)   // skip 2 s of settling
            {
                std::fill (w.begin(), w.end(), 0.0f);
                for (int i = 0; i < N; ++i) w[(size_t) i] = x[st + (size_t) i] * (float) (0.5 - 0.5 * std::cos (2 * kPi * i / N));
                fft.performFrequencyOnlyForwardTransform (w.data());
                for (int k = 1; k < N / 2; ++k)
                {
                    const double f = k * FS / N;
                    for (int bnd = 0; bnd < count; ++bnd)
                        if (f >= edges[bnd] && f < edges[bnd + 1]) out[(size_t) bnd] += (double) w[(size_t) k] * w[(size_t) k];
                }
            }
            for (auto& e : out) e = 10 * std::log10 (e / frames * (16.0 / (3.0 * N * N)) + 1e-30);
        };
        // One-sided FFT power, corrected for the periodic Hann window's 3/8 mean square.
        if (zones) std::printf ("Added signal, RMS dBFS per band, 4x, Zener off (unequal bandwidths)\n%-12s", "");
        else std::printf ("residual per octave band, 4x: dB re the clean signal in the band   [absolute, dB re the first row's residual]\n%-12s", "");
        for (int bnd = 0; bnd < count; ++bnd) std::printf ("  %5.0f-%-5.0f", edges[bnd], edges[bnd + 1]);
        std::printf ("\n");
        std::vector<double> offRes;
        for (auto& c : set)
        {
            const double knob = std::getenv ("LUSTRE_DRIVE") ? std::atof (std::getenv ("LUSTRE_DRIVE")) / 30.0 : 0.0;   // DRIVE 0..30
            Voicing v = cashmereVoicing (c.r, c.b, c.rv, c.bv, knob, false);
            if (c.r || c.b) v = apply (v);
            CashmereEngine eng; eng.limit20k = true; eng.adaa = true; eng.setVoicing (v); eng.prepare (FS, 480, 1);
            eng.setOversamplingIndex (1, true); eng.setAnalysis (true); eng.reset();
            std::vector<float> res ((size_t) total), cln ((size_t) total), buf (480);
            for (int pos = 0; pos < total; pos += 480)
            {
                std::copy (in.begin() + pos, in.begin() + pos + 480, buf.begin());
                float* ch[1] = { buf.data() }; juce::dsp::AudioBlock<float> b (ch, 1, 480);
                eng.process (b);
                std::copy (eng.getResidual (0), eng.getResidual (0) + 480, res.begin() + pos);
                std::copy (eng.getClean (0), eng.getClean (0) + 480, cln.begin() + pos);
            }
            std::vector<double> rb, cb; bandsOf (res, rb); bandsOf (cln, cb);
            if (offRes.empty()) offRes = rb;
            std::printf ("%-12s", c.n);
            for (int bnd = 0; bnd < count; ++bnd)
                if (zones) std::printf ("  %11.1f", rb[(size_t) bnd]);
                else std::printf ("  %5.1f [%+4.0f]", rb[(size_t) bnd] - cb[(size_t) bnd], rb[(size_t) bnd] - offRes[(size_t) bnd]);
            std::printf ("\n");
        }
        return 0;
    }
    if (argc > 1 && std::string (argv[1]) == "voicing")
    {
        // voicing <red 0|1> <blue 0|1> <r 0..30> <b 0..30> [drive 0..30]: the Voicing cashmereVoicing gives
        if (argc < 6) { std::printf ("usage: voicing redOn blueOn r b [drive]\n"); return 1; }
        const Voicing v = cashmereVoicing (std::atoi (argv[2]) != 0, std::atoi (argv[3]) != 0, std::atof (argv[4]) / 30.0,
                                       std::atof (argv[5]) / 30.0, argc > 6 ? std::atof (argv[6]) / 30.0 : 0.0, false);
        std::printf ("tilt H %.2f dB @ %.0f, L %.2f dB @ %.0f | emphH %.2f emphL %.2f | drive %.4f knee %.2f bias %.3f biasEnv %.3f | "
                     "core %.3f | even %.4f evenSat %.3f evenFc %.1f | hyst %.3f hystW %.3f hystFc %.1f | gain %.2f\n",
                     v.tiltH, v.tiltHf, v.tiltL, v.tiltLf, v.emphH, v.emphL, v.drive, v.knee, v.bias, v.biasEnv,
                     v.core, v.even, v.evenSat, v.evenFc, v.hyst, v.hystW, v.hystFc, v.gainDb);
        return 0;
    }
    if (argc > 1 && std::string (argv[1]) == "bands")
    {
        // where each colour saturates across frequency: THD (dB, harmonics 2..7 below 20 kHz) per tone,
        // and band averages: lows 50-200 Hz, low-mids 200-500 Hz, high-mids/highs 2-6 kHz; then H2 and H3
        // band averages (Red should sit in 2-6 kHz, Blue in 60-500 Hz with odd and even, Both = purple = both)
        struct S { const char* n; bool r, b; double rv, bv; };
        const S set[] { { "Cashmere off", false, false, 0, 0 },
                        { "Red 8", true, false, 8 / 30.0, 0 }, { "Red 15", true, false, 0.5, 0 }, { "Red 22", true, false, 22 / 30.0, 0 }, { "Red 30", true, false, 1, 0 },
                        { "Blue 8", false, true, 0, 8 / 30.0 }, { "Blue 15", false, true, 0, 0.5 }, { "Blue 22", false, true, 0, 22 / 30.0 }, { "Blue 30", false, true, 0, 1 },
                        { "Both 8/8", true, true, 8 / 30.0, 8 / 30.0 }, { "Both 15/15", true, true, 0.5, 0.5 }, { "Both 22/22", true, true, 22 / 30.0, 22 / 30.0 },
                        { "Both 30/30", true, true, 1, 1 }, { "Both R30/B15", true, true, 1, 0.5 }, { "Both R15/B30", true, true, 0.5, 1 } };
        const double fs[] { 50, 100, 200, 300, 500, 1000, 2000, 3000, 4000, 6000 };
        auto tdb = [] (double pct) { return 20 * std::log10 (std::max (pct, 1e-7) / 100.0); };
        const bool brief = argc > 2 && std::string (argv[2]) == "brief";
        for (double L : { -12.0, -6.0, 0.0 })
        {
            if (brief) std::printf ("\n%+.0f dBFS                  THD: lows  l-mid  1k    2-6k |  H2: lows  l-mid 2-6k |  H3: lows  l-mid 2-6k | gain 50/100 Hz re 1k\n", L);
            else
            {
                std::printf ("\nTHD dB at %+.0f dBFS     ", L);
                for (double f : fs) std::printf (" %6.0f", f);
                std::printf ("  |   lows  l-mid  2-6k  (2-6k minus lows) |  H2 lows l-mid 2-6k |  H3 lows l-mid 2-6k\n");
            }
            for (auto& c : set)
            {
                std::printf ("%-22s", c.n);
                double t[10], h2[10], h3[10], g[10]; int i = 0;
                for (double f : fs)
                {
                    const Res m = measure (cashmereVoicing (c.r, c.b, c.rv, c.bv, 0, false), f, L);
                    t[i] = tdb (m.thd); h2[i] = m.h[0]; h3[i] = std::min (m.h[1], 0.0); g[i] = m.gain;
                    if (! brief) std::printf (" %6.1f", t[i]);
                    ++i;
                }
                auto lo = [] (const double* x) { return (x[0] + x[1] + x[2]) / 3; };
                auto lm = [] (const double* x) { return (x[3] + x[4]) / 2; };
                auto hi = [] (const double* x) { return (x[6] + x[7] + x[8] + x[9]) / 4; };
                auto hi3 = [] (const double* x) { return (x[6] + x[7] + x[8]) / 3; };   // H3 of 6 kHz is above 20 kHz
                if (brief) std::printf ("     %6.1f %6.1f %6.1f %6.1f | %6.1f %6.1f %6.1f | %6.1f %6.1f %6.1f | %+5.2f %+5.2f\n",
                                        lo (t), lm (t), t[5], hi (t), lo (h2), lm (h2), hi (h2), lo (h3), lm (h3), hi3 (h3), g[0] - g[5], g[1] - g[5]);
                else std::printf ("  | %6.1f %6.1f %6.1f  %+6.1f | %6.1f %6.1f %6.1f | %6.1f %6.1f %6.1f\n", lo (t), lm (t), hi (t), hi (t) - lo (t),
                                  lo (h2), lm (h2), hi (h2), lo (h3), lm (h3), hi3 (h3));
            }
        }
        return 0;
    }
    if (argc > 1 && std::string (argv[1]) == "adaa") return adaaReport();
    if (argc > 1 && std::string (argv[1]) == "memory") return memReport();
    if (argc > 1 && std::string (argv[1]) == "sweep")
    {
        // every knob in fine steps between the table positions: the sound should change smoothly
        auto row = [] (const char* lab, double x, const Voicing& v)
        {
            const Res a = measure (v, 50.0, -12), b = measure (v, 100.0, -6), c = measure (v, 1000.0, -6), d = measure (v, 4000.0, 0);
            std::printf ("%-10s %5.2f | 50 Hz -12: H2 %6.1f H3 %6.1f | THD%% 100 Hz -6 %6.3f  1 kHz -6 %6.3f  4 kHz 0 %6.3f (gain %+5.2f)\n",
                         lab, x, a.h[0], a.h[1], b.thd, c.thd, d.thd, d.gain);
        };
        for (int i = 0; i <= 30; i += 2) row ("Red", i, cashmereVoicing (true, false, i / 30.0, 0, 0, false));
        for (int i = 0; i <= 30; i += 2) row ("Blue", i, cashmereVoicing (false, true, 0, i / 30.0, 0, false));
        for (int i = 0; i <= 30; i += 2) row ("Both=", i, cashmereVoicing (true, true, i / 30.0, i / 30.0, 0, false));
        for (int i = 0; i <= 30; i += 2) row ("Both R/B15", i, cashmereVoicing (true, true, i / 30.0, 0.5, 0, false));
        for (int i = 0; i <= 30; i += 2) row ("Both B/R15", i, cashmereVoicing (true, true, 0.5, i / 30.0, 0, false));
        for (int i = 0; i <= 30; i += 2) row ("Red15 harm", i, cashmereVoicing (true, false, 0.5, 0, i / 30.0, false));
        for (int i = 0; i <= 30; i += 2) row ("Blue15 harm", i, cashmereVoicing (false, true, 0, 0.5, i / 30.0, false));
        for (int i = 0; i <= 30; i += 2) row ("Both15 harm", i, cashmereVoicing (true, true, 0.5, 0.5, i / 30.0, false));
        // DRIVE also sets the Zener: Cashmere off with the Zener on shows the Zener alone
        for (int i = 0; i <= 30; i += 2) row ("Zener drv", i, cashmereVoicing (false, false, 0, 0, i / 30.0, true));
        for (int i = 0; i <= 30; i += 3) row ("All+Zener", i, cashmereVoicing (true, true, i / 30.0, i / 30.0, i / 30.0, true));
        return 0;
    }

    struct C { const char* n; Voicing v; };
    C cases[] = {
        { "Cashmere off", cashmereVoicing (false, false, 0, 0, 0, false) },
        { "Red 15", cashmereVoicing (true, false, 0.5, 0, 0, false) },
        { "Red 30", cashmereVoicing (true, false, 1, 0, 0, false) },
        { "Blue 15", cashmereVoicing (false, true, 0, 0.5, 0, false) },
        { "Blue 30", cashmereVoicing (false, true, 0, 1, 0, false) },
        { "Red 15 + Harmonics 15", cashmereVoicing (true, false, 0.5, 0, 0.5, false) },
        { "Both 15/15", cashmereVoicing (true, true, 0.5, 0.5, 0, false) },
        { "Both 15/15 + Harmonics 15", cashmereVoicing (true, true, 0.5, 0.5, 0.5, false) },
        { "Both 30/30 + Harm 30 + Zener", cashmereVoicing (true, true, 1, 1, 1, true) },
    };
    std::printf ("\n== THD %% at 40 Hz / 100 Hz / 1 kHz / 5 kHz (8x) ==\n%-30s %-28s %-28s\n", "", "@ -12 dBFS", "@ 0 dBFS");
    for (auto& c : cases)
    {
        std::printf ("%-30s", c.n);
        for (double l : { -12.0, 0.0 })
        {
            for (double f : { 40.0, 100.0, 1000.0, 5000.0 }) std::printf (" %6.2f", measure (c.v, f, l).thd);
            std::printf ("   ");
        }
        std::printf ("\n");
    }
    std::printf ("\n== Generated content at 20 kHz and above (0 dBFS, heaviest Cashmere setting) ==\n");
    for (double f : { 10007.0, 7001.0, 5011.0, 3001.0 })
        bandReport ("Both 30/30 + Harm 30 + Zener", cases[8].v, 2, f, 0.0);
    bandReport ("Red 30", cases[2].v, 2, 7001.0, 0.0);
    bandReport ("Red 30", cases[2].v, 2, 1000.0, 0.0);
    std::printf ("\n== Aliasing: 9973 Hz and 5011 Hz sines at 0 dBFS (worst-case settings) ==\n");
    for (int os = 0; os < 3; ++os)
    {
        aliasReport ("Both 30/30 + H30 + Zener, 9973 Hz", cases[8].v, os, 9973.0, 0.0);
        aliasReport ("Blue 30, 9973 Hz", cases[4].v, os, 9973.0, 0.0);
        aliasReport ("Red 30, 9973 Hz", cases[2].v, os, 9973.0, 0.0);   // Red works on the highs since 2026-12-12
        aliasReport ("Both 30/30 + H30 + Zener, 5011 Hz", cases[8].v, os, 5011.0, 0.0);
        // the Zener doing most of the work: Cashmere off, DRIVE 25 (the old Zener), +6 dBFS (about 4 dB of Zener compression)
        aliasReport ("Zener only +6 dBFS, 9973 Hz", cashmereVoicing (false, false, 0, 0, 25.0 / 30.0, true), os, 9973.0, 6.0);
        aliasReport ("Zener only +6 dBFS, 5011 Hz", cashmereVoicing (false, false, 0, 0, 25.0 / 30.0, true), os, 5011.0, 6.0);
    }
    return 0;
}

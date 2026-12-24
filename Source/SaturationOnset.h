#pragma once

#include <juce_core/juce_core.h>
#include <juce_dsp/juce_dsp.h>
#include <atomic>
#include <functional>
#include <complex>
#include <vector>
#include <cmath>
#include "CashmereEngine.h"

// ---------------------------------------------------------------------------
// Where the saturation starts, for one voicing: the input level (dBFS, after the input trim, i.e.
// what drives the engine) at which the distortion of a steady sine first reaches 0.1 % THD
// ("begins") and 1 % THD ("driven"). Measured, not modelled: sines at 100 Hz, 1 kHz and 5 kHz go
// through a CashmerePath with this voicing (4x, no ADAA, at 48 kHz) at levels from -40 to +12 dBFS in
// 2 dB steps; the earliest of the three frequencies wins (Red saturates the highs first, Blue the
// lows), and the crossing is interpolated on a log scale between steps. kNever = not reached by
// +12 dBFS. THD = harmonics 2..7 below 20 kHz, re the fundamental.
//
// Input meter (LustreAudioProcessorEditor): a background thread runs this whenever the voicing
// changes (about 0.1 s of work); the editor reads the latest result.
namespace lustre
{

struct OnsetLevels { float begins, driven; };

class SaturationOnset : private juce::Thread
{
public:
    static constexpr float kNever = 99.0f;
    static constexpr double kBeginsThd = 0.001, kDrivenThd = 0.01;

    SaturationOnset() : juce::Thread ("Lustre saturation onset") { startThread (juce::Thread::Priority::low); }
    ~SaturationOnset() override { signalThreadShouldExit(); notify(); stopThread (4000); }

    // Message thread: work out the levels for this voicing (does nothing if it's the one already asked for).
    void request (const Voicing& v)
    {
        {
            const juce::ScopedLock sl (lock);
            if (same (v, pending) && requested > 0) return;
            pending = v;
            ++requested;
            OnsetLevels hit;
            if (cached (v, hit))   // seen before in this process (e.g. the window was reopened): no work
            {
                resBegins = hit.begins; resDriven = hit.driven;
                done = requested.load();
                return;
            }
        }
        notify();
    }
    // Latest result (any thread); ready() is false until the first one is in.
    bool ready() const noexcept { return done.load() > 0; }
    float begins() const noexcept { return resBegins.load(); }
    float driven() const noexcept { return resDriven.load(); }

    // THD (ratio) of a steady sine at 'freq' and 'levelDb' through a path with this voicing.
    struct Probe
    {
        CashmerePath path;
        juce::AudioBuffer<float> buf { 1, 512 };
        Probe()
        {
            path.prepare (kRate, 512, 1, 1);   // 4x
            path.adaa = false;
            path.setOutputDelay (0.0);
        }
        double thd (const Voicing& v, double freq, double levelDb)
        {
            path.reset();
            path.setVoicing (v);
            path.snapToTarget();
            const double amp = std::pow (10.0, levelDb / 20.0);
            const int settle = 2400, measure = 4800;   // 50 ms, then 100 ms (whole cycles at 100 / 1k / 5k Hz)
            std::complex<double> acc[8] {};
            const int harmonics = juce::jmin (7, (int) (20000.0 / freq));
            int n = 0;
            while (n < settle + measure)
            {
                const int len = juce::jmin (512, settle + measure - n);
                float* x = buf.getWritePointer (0);
                for (int i = 0; i < len; ++i)
                    x[i] = (float) (amp * std::sin (juce::MathConstants<double>::twoPi * freq * (double) (n + i) / kRate));
                juce::dsp::AudioBlock<float> block (buf.getArrayOfWritePointers(), 1, (size_t) len);
                path.process (block);
                for (int i = 0; i < len; ++i)
                    if (n + i >= settle)
                        for (int k = 1; k <= harmonics; ++k)
                            acc[k] += (double) x[i] * std::polar (1.0, -juce::MathConstants<double>::twoPi * freq * k * (double) (n + i) / kRate);
                n += len;
            }
            const double h1 = std::abs (acc[1]);
            double e = 0.0;
            for (int k = 2; k <= harmonics; ++k) e += std::norm (acc[k]);
            return h1 > 0.0 ? std::sqrt (e) / h1 : 0.0;
        }
    };

    // The whole measurement, on the calling thread. 'abort' is polled between levels.
    static OnsetLevels compute (const Voicing& v, std::function<bool()> abort = {})
    {
        Probe probe;
        OnsetLevels r { kNever, kNever };
        for (double f : { 100.0, 1000.0, 5000.0 })
        {
            double prevL = 0.0, prevT = 0.0;
            bool gotBegins = false;
            for (double l = -40.0; l <= 12.0 + 1.0e-9; l += 2.0)
            {
                if (abort && abort()) return r;
                const double t = juce::jmax (probe.thd (v, f, l), 1.0e-9);
                auto crossing = [&] (double thr)   // level where THD passes thr, interpolated in log THD
                {
                    if (l <= -40.0 || prevT >= thr) return l;
                    const double a = std::log (thr / prevT) / std::log (t / prevT);
                    return prevL + juce::jlimit (0.0, 1.0, a) * (l - prevL);
                };
                if (! gotBegins && t >= kBeginsThd) { r.begins = juce::jmin (r.begins, (float) crossing (kBeginsThd)); gotBegins = true; }
                if (t >= kDrivenThd) { r.driven = juce::jmin (r.driven, (float) crossing (kDrivenThd)); break; }
                if (l >= r.driven) break;   // another frequency already got there sooner
                prevL = l; prevT = t;
            }
        }
        return r;
    }

    static constexpr double kRate = 48000.0;

private:
    static bool same (const Voicing& a, const Voicing& b) noexcept
    {
        for (int i = 0; i < Voicing::kNum; ++i)
            if (a[i] != b[i]) return false;
        return a.depth == b.depth && a.airSeconds == b.airSeconds && a.zones == b.zones && a.blueMix == b.blueMix && a.programReturns == b.programReturns && a.transformerReturn == b.transformerReturn && a.shaped == b.shaped && a.feedback == b.feedback && a.colours == b.colours;
    }

    void run() override
    {
        int seen = 0;
        while (! threadShouldExit())
        {
            Voicing v; int gen;
            {
                const juce::ScopedLock sl (lock);
                v = pending; gen = requested;
            }
            if (gen == seen) { wait (-1); continue; }
            const auto r = compute (v, [&] { return threadShouldExit() || requested.load() != gen; });
            if (threadShouldExit()) return;
            if (requested.load() != gen) continue;   // superseded: start on the newer one
            remember (v, r);
            resBegins = r.begins; resDriven = r.driven;
            done = gen;
            seen = gen;
        }
    }

    // Process-wide memo of recent results (shared by every editor), so reopening a window or going
    // back to an earlier setting shows the marks at once instead of recomputing (~0.1 s of a core).
    struct Memo { juce::CriticalSection lock; std::vector<std::pair<Voicing, OnsetLevels>> items; };
    static Memo& memo() { static Memo m; return m; }
    static bool cached (const Voicing& v, OnsetLevels& out)
    {
        auto& m = memo(); const juce::ScopedLock sl (m.lock);
        for (auto& [k, r] : m.items) if (same (k, v)) { out = r; return true; }
        return false;
    }
    static void remember (const Voicing& v, OnsetLevels r)
    {
        auto& m = memo(); const juce::ScopedLock sl (m.lock);
        for (auto& [k, x] : m.items) if (same (k, v)) return;
        if (m.items.size() >= 64) m.items.erase (m.items.begin());
        m.items.emplace_back (v, r);
    }

    juce::CriticalSection lock;
    Voicing pending;
    std::atomic<int> requested { 0 }, done { 0 };
    std::atomic<float> resBegins { kNever }, resDriven { kNever };
};

} // namespace lustre

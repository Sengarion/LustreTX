#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

// Depth (3.2.0): one switch, two parts, both inside Red only.
//
// Steady Red: what Red adds used to fall 12-18 dB when the music got
// 12 dB quieter, Blue's only 6-8. When the highs are quiet, Red's input is raised and what Red adds is
// lowered by the same amount after the knee, so quiet passages keep Red's colour. The clean signal never
// passes through this gain. Loud passages (above kPivotDb) are unchanged.
//
// Air: loud sound steepens in air because the pressure itself changes the speed of
// sound, x(t - D x(t)). To second order that adds -(D/2) d/dt (x^2): a 2nd harmonic that rises 6 dB per octave,
// so there is almost none in the lows, and no net delay that could move the stereo image.
namespace lustre
{
class RedDepth
{
public:
    static constexpr double kPivotDb = -30.0;  // level of the highs (rms, dBFS into the engine) where the lift starts
    static constexpr double kSlope = 0.60;     // dB of lift per dB below the pivot
    static constexpr double kMaxDb = 9.0, kKneeDb = 6.0;
    static constexpr int kHold = 8;            // samples between two level readings

    void prepare (double rate, int maxBlock)
    {
        auto step = [rate] (double s) { return -std::expm1 (-1.0 / (s * rate)); };
        hp = -std::expm1 (-2.0 * 3.14159265358979323846 * 1500.0 / rate);
        rms = step (0.008); fall = step (0.0015); rise = step (0.250); glide = step (0.030);
        gains.assign ((size_t) std::max (1, maxBlock) + 1, 1.0);
        airs.assign (gains.size(), 0.0);
        reset();
    }
    void setTarget (bool on) noexcept { target = on ? 1.0 : 0.0; }
    void snap() noexcept { amount = target; }
    void reset() noexcept
    {
        for (auto& c : lp) c[0] = c[1] = 0;
        energy = 0; count = last = 0; amount = target;
        level = wanted = 1.0;
        if (! gains.empty()) { airs[0] = shape (amount); gains[0] = 1.0; }
    }
    void adopt (const RedDepth& o) noexcept
    {
        for (int c = 0; c < 2; ++c) for (int j = 0; j < 2; ++j) lp[c][j] = o.lp[c][j];
        energy = o.energy; count = o.count; amount = o.amount; target = o.target;
        level = o.level; wanted = o.wanted; last = 0;
        if (! gains.empty()) { airs[0] = shape (amount); gains[0] = 1.0 + airs[0] * (level - 1.0); }
    }
    bool active() const noexcept { return amount > 0.0 || target > 0.0; }
    // Air's share (0..1) per input sample, laid out like the gains
    const double* airAmounts() const noexcept { return airs.data(); }

    static double liftDb (double db) noexcept
    {
        const double under = kPivotDb - db;   // soft knee around the pivot
        const double u = under <= -0.5 * kKneeDb ? 0.0
                       : under >= 0.5 * kKneeDb ? under
                       : (under + 0.5 * kKneeDb) * (under + 0.5 * kKneeDb) / (2.0 * kKneeDb);
        return std::min (kMaxDb, kSlope * u);
    }

    // One gain per input sample, the same for both channels: [0] is the last one of the previous block.
    // The channels are the undelayed input, which leads Red's filtered band by its FIR radius (4.7 ms).
    const double* process (const float* const* x, int channels, int n) noexcept
    {
        gains[0] = gains[(size_t) last];
        airs[0] = airs[(size_t) last];
        for (int i = 0; i < n; ++i)
        {
            double p = 0;
            for (int c = 0; c < channels; ++c)
            {
                double v = x[c][i];
                for (auto& s : lp[c]) { s += hp * (v - s); v -= s; }
                p += v * v;
            }
            energy += rms * (p / channels - energy);
            if (++count >= kHold)
            {
                count = 0;
                wanted = std::pow (10.0, liftDb (10.0 * std::log10 (energy + 1.0e-20)) / 20.0);
            }
            level += (wanted < level ? fall : rise) * (wanted - level);
            amount += glide * (target - amount);
            if (std::abs (target - amount) < 1.0e-5) amount = target;
            const double a = airs[(size_t) i + 1] = shape (amount);
            gains[(size_t) i + 1] = 1.0 + a * (level - 1.0);
        }
        last = n;
        return gains.data();
    }

private:
    static double shape (double a) noexcept { return a * a * (3.0 - 2.0 * a); }   // no corner at either end of a switch
    double lp[2][2] {};
    double hp = 0, rms = 0, fall = 0, rise = 0, glide = 0;
    double energy = 0, level = 1, wanted = 1, amount = 0, target = 0;
    int count = 0, last = 0;
    std::vector<double> gains, airs;
};

// Air on one channel at the oversampled rate. A gentle low-pass (5 kHz, 6 dB per octave) before the square
// keeps it in the presence range: without it most of the effect landed at 6-20 kHz. The square is
// limited well above full scale so an overload can't run away.
struct AirSteepening
{
    double previous = 0, lp = 0, step = 0;
    void prepare (double rate) noexcept { step = -std::expm1 (-2.0 * 3.14159265358979323846 * 5000.0 / rate); reset(); }
    void reset() noexcept { previous = lp = 0; }
    // halfSeconds = D / 2; returns what to add to x
    double process (double x, double halfSeconds, double rate) noexcept
    {
        lp += step * (x - lp);
        const double q = lp * lp, s = q / (1.0 + 0.25 * q);
        const double d = (s - previous) * rate;
        previous = s;
        return -halfSeconds * d;
    }
};
}

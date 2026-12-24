#pragma once
#include <algorithm>
#include <cmath>

namespace lustre
{
// Nominal transformer return, with linear interpolation between Cashmere detents.
inline double nominalReturn (double amount) noexcept
{
    constexpr double points[] {0.30, 0.27, 0.21, 0.15, 0.10, 0.05, 0.02};
    const double pos = 6.0 * std::clamp (amount, 0.0, 1.0);
    const int i = std::min (5, int (pos));
    return points[i] + (points[i+1] - points[i]) * (pos - i);
}

// One feed-forward detector per colour. Measure stereo mean power before
// emphasis, so a loud channel cannot shift the image or phase-cancel its peer.
struct ProgramFeedback
{
    double energy = 0, relief = 0, nominal = 0;
    double rmsStep = 0, attack = 0, recovery = 0, glide = 0, pivot = 0;
    void prepare (double rate, bool red) noexcept
    {
        auto step = [rate] (double seconds) { return -std::expm1 (-1.0 / (seconds * rate)); };
        rmsStep = step (0.010);
        attack = step (0.020);
        recovery = step (0.280);
        glide = step (0.030);
        pivot = std::pow (10.0, (red ? -30.0 : -22.0) / 10.0);
    }
    void reset (double amount) noexcept { energy = relief = 0; nominal = amount; }
    void adopt (const ProgramFeedback& previous) noexcept
    {
        energy = previous.energy;
        relief = previous.relief;
        nominal = previous.nominal;
    }
    double gain() const noexcept { return nominal * (1.0 - relief); }
    double process (double power, double target) noexcept
    {
        nominal += glide * (target - nominal);
        energy += rmsStep * (power - energy);
        const double reduction = 0.45 * energy / (energy + pivot);
        relief += (reduction > relief ? attack : recovery) * (reduction - relief);
        return gain();
    }
};
}
